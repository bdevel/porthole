#!/usr/bin/env python3
"""Turns an EPUB into a book for the Watcher's Books app.

  tools/make_book.py frankenstein.epub            # writes 1A2B3C4D.BOK here
  tools/make_book.py -o /Volumes/SDCARD/books *.epub

`watcher book` does this and sends the result over Wi-Fi, so you only need this
to copy books straight to the SD card's books folder.

A .BOK file is, in order (all numbers are 32 bit, little endian):

  header     256 bytes, see HEADER below
  chapters   72 bytes each: offset into the text, length, words, title
  cover      a small JPEG, or nothing
  text       UTF-8. Each paragraph ends with a newline, and can start with one
             of the marks below. Spaces are always single.

Title pages, copyright pages, notes and the like are left out. So are the
numbers that link to notes.
"""
import argparse
import html.parser
import os
import posixpath
import re
import struct
import subprocess
import sys
import tempfile
import unicodedata
import urllib.parse
import xml.etree.ElementTree as ET
import zipfile
import zlib

MAGIC, VERSION = b"WBOK", 1
# magic, version, words, length of the text, length of the cover, number of chapters, the chapter to start at
HEADER = struct.Struct("<4s6I120s80s28x")
CHAPTER = struct.Struct("<3I60s")
assert HEADER.size == 256 and CHAPTER.size == 72

HEADING, BREAK, LINE = "\x01", "\x02", "\x03"  # LINE is a line of verse, an address and so on, which is not indented

MAX_CHAPTER = 200_000   # bytes, as the Watcher loads a whole chapter. Longer ones are split
MAX_CHAPTERS = 600
MAX_PART = 20_000_000   # no file inside a book should be bigger than this once unpacked
COVER_SIZE = (168, 240)

# Kinds of page that are not part of the story, by epub:type and, for books without those, by file name.
SKIP_TYPES = {"titlepage", "halftitlepage", "imprint", "colophon", "copyright-page", "endnotes", "footnotes",
              "footnote", "endnote", "rearnotes", "toc", "loi", "lot", "landmarks", "page-list", "index", "cover"}
SKIP_NAMES = re.compile(r"^(cover|(half)?-?title-?page|imprint|colophon|(un)?copyright|license|toc|contents|nav|"
                        r"endnotes|footnotes|notes|index|wrap\d*)\b", re.I)
SKIP_IDS = {"pg-header", "pg-footer", "pg-machine-header", "pg-start-separator", "pg-end-separator"}
SKIP_TAGS = {"head", "script", "style", "nav", "svg", "math", "audio", "video", "object", "rt", "rp"}
VOID_TAGS = {"br", "hr", "img", "meta", "link", "input", "col", "wbr", "source"}
BLOCK_TAGS = {"p", "div", "section", "article", "blockquote", "li", "ul", "ol", "dl", "dt", "dd", "tr", "table",
              "header", "footer", "hgroup", "figure", "figcaption", "pre", "body", "aside"}
HEADING_TAGS = {"h1", "h2", "h3", "h4", "h5", "h6"}

REMOVE = re.compile("[­ -‏ -‮⁠-⁤︀-️﻿]")
SPACES = re.compile("[\\s   -   　]+")
REPLACE = str.maketrans({"‐": "-", "‑": "-", "‒": "–", "−": "-", "―": "—",
                         "⸺": "——", "⸻": "———", "⁄": "/", "ʼ": "’",
                         "′": "'", "″": '"', "‛": "‘", "⋮": "…", "⋯": "…"})

# Where a word ends, the same as in reader.c: at a space, and after a long dash unless something follows that
# belongs with it.
WORD = re.compile("[^ \n—]*—+[”’\"'),.;:!?…]*|[^ \n—]+")


def letters():
    """Letters the Watcher's fonts have, besides plain ones. tools/make-accents.py makes exactly these."""
    found = set("–—‘’‚“”„†‡…‹›€™")
    found |= {chr(c) for c in range(0xA1, 0x180) if c not in (0xAD, 0x149)}
    for base in "aăâeêioôơuưy":
        for tone in ("", "̀", "́", "̃", "̉", "̣"):
            letter = unicodedata.normalize("NFC", base + tone)
            found |= {letter, letter.upper()}
    return {c for c in found if ord(c) > 127}


class Missing(dict):
    """Counts letters that could not be shown."""

    def add(self, letter):
        self[letter] = self.get(letter, 0) + 1


def clean(text, known, missing):
    """Plain, single spaced text that only uses letters the Watcher has."""
    text = unicodedata.normalize("NFC", REMOVE.sub("", text)).translate(REPLACE)
    text = SPACES.sub(" ", text).strip()
    out = []
    for c in text:
        if " " <= c <= "~" or c in known:
            out.append(c)
            continue
        # Such as a ligature, a full width letter, or a letter with an accent we do not have.
        plain = "".join(p for p in unicodedata.normalize("NFKD", c) if " " <= p <= "~" or p in known)
        if not plain:
            missing.add(c)
        out.append(plain or "?")
    return "".join(out)


class Page(html.parser.HTMLParser):
    """Collects the paragraphs of one file of a book, as (mark, text)."""

    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.paragraphs, self.text = [], []
        self.stack = []           # (tag, skipped, heading, verse)
        self.body_types = set()
        self.after_br = False

    def state(self):
        return self.stack[-1][1:] if self.stack else (False, False, False)

    def flush(self, line=False):
        text = "".join(self.text)
        self.text = []
        if text.strip():
            _, heading, verse = self.state()
            mark = HEADING if heading else LINE if verse or line or self.after_br else ""
            self.paragraphs.append((mark, text))
        self.after_br = line

    def handle_starttag(self, tag, attrs):
        attrs = {k: v or "" for k, v in attrs}
        types = set(attrs.get("epub:type", "").split())
        skipped, heading, verse = self.state()
        if tag in VOID_TAGS:
            if tag == "br" and not skipped:
                self.flush(line=True)
            elif tag == "hr" and not skipped:
                self.flush()
                self.paragraphs.append((BREAK, ""))
            return
        if tag in BLOCK_TAGS or tag in HEADING_TAGS:
            if not skipped:
                self.flush()
        elif tag in ("td", "th"):
            self.text.append(" ")
        if tag == "body":
            self.body_types = types
        elif tag in ("section", "article") and len(self.stack) <= 2:
            self.body_types = self.body_types | types
        classes = set(attrs.get("class", "").split())
        skipped = (skipped or tag in SKIP_TAGS or "noteref" in types or bool(types & SKIP_TYPES)
                   or attrs.get("id") in SKIP_IDS or bool(classes & SKIP_IDS)
                   or attrs.get("role") in ("doc-noteref", "doc-backlink"))
        heading = heading or tag in HEADING_TAGS or tag == "hgroup"
        verse = verse or any(t.startswith("z3998:") and t[6:] in ("verse", "poem", "song", "hymn") for t in types)
        self.stack.append((tag, skipped, heading, verse))

    def handle_startendtag(self, tag, attrs):
        self.handle_starttag(tag, attrs)
        if tag not in VOID_TAGS:
            self.handle_endtag(tag)

    def handle_endtag(self, tag):
        if tag in VOID_TAGS or not any(s[0] == tag for s in self.stack):
            return
        while True:
            top = self.stack[-1][0]
            if (top in BLOCK_TAGS or top in HEADING_TAGS) and not self.state()[0]:
                self.flush()
                self.after_br = False
            self.stack.pop()
            if top == tag:
                return

    def handle_data(self, data):
        if not self.state()[0]:
            self.text.append(data)

    def close(self):
        super().close()
        self.flush()


def local(element):
    return element.tag.rsplit("}", 1)[-1]


class Book:
    """Reads an EPUB. Nothing is unpacked to disk, apart from a copy of the cover."""

    def __init__(self, path):
        self.zip = zipfile.ZipFile(path)
        container = self.xml("META-INF/container.xml")
        self.opf = next(e.get("full-path") for e in container.iter() if local(e) == "rootfile")
        package = self.xml(self.opf)
        self.items, self.spine, self.title, self.author = {}, [], "", ""
        cover_id = None
        for e in package.iter():
            name = local(e)
            if name == "item":
                self.items[e.get("id")] = (self.path(self.opf, e.get("href")), e.get("media-type") or "",
                                           (e.get("properties") or "").split())
            elif name == "itemref" and e.get("linear") != "no":
                self.spine.append(e.get("idref"))
            elif name == "title" and not self.title:
                self.title = " ".join((e.text or "").split())
            elif name == "creator" and not self.author:
                self.author = " ".join((e.text or "").split())
            elif name == "meta" and e.get("name") == "cover":
                cover_id = e.get("content")
        covers = [i for i in self.items.values() if "cover-image" in i[2]]
        if cover_id in self.items:
            covers.append(self.items[cover_id])
        self.cover_path = covers[0][0] if covers else None

    def path(self, base, href):
        href = urllib.parse.unquote((href or "").split("#")[0])
        return posixpath.normpath(posixpath.join(posixpath.dirname(base), href))

    def read(self, name):
        if self.zip.getinfo(name).file_size > MAX_PART:
            raise ValueError(f"{name} is too big")
        return self.zip.read(name)

    def xml(self, name):
        data = self.read(name)
        if b"<!ENTITY" in data:  # no real book needs these, and they can be made to use up all the memory
            raise ValueError(f"{name} defines its own entities")
        return ET.fromstring(data)

    def chapter_names(self):
        """What the table of contents calls each file."""
        names = {}
        for path, kind, properties in self.items.values():
            if path not in self.zip.namelist():
                continue
            if "nav" in properties:
                for e in self.xml(path).iter():
                    if local(e) == "nav" and "toc" in (e.get("{http://www.idpf.org/2007/ops}type") or "toc"):
                        for a in e.iter():
                            if local(a) == "a" and a.get("href"):
                                names.setdefault(self.path(path, a.get("href")), "".join(a.itertext()))
            elif kind == "application/x-dtbncx+xml":
                for e in self.xml(path).iter():
                    if local(e) == "navPoint":
                        src = next((c.get("src") for c in e if local(c) == "content"), None)
                        label = next((c for c in e if local(c) == "navLabel"), None)
                        if src and label is not None:
                            names.setdefault(self.path(path, src), "".join(label.itertext()))
        return names

    def cover(self):
        """The cover as a small JPEG, made by macOS's sips. b"" if there is none, or it cannot be read."""
        if not self.cover_path or self.cover_path not in self.zip.namelist():
            return b""
        with tempfile.TemporaryDirectory() as tmp:
            src = os.path.join(tmp, "cover" + os.path.splitext(self.cover_path)[1].lower())
            out = os.path.join(tmp, "small.jpg")
            with open(src, "wb") as f:
                f.write(self.read(self.cover_path))
            try:
                found = subprocess.run(["sips", "-g", "pixelWidth", "-g", "pixelHeight", src],
                                       capture_output=True, text=True).stdout
                w, h = (int(re.search(k + r": (\d+)", found).group(1)) for k in ("pixelWidth", "pixelHeight"))
                scale = min(COVER_SIZE[0] / w, COVER_SIZE[1] / h)
                size = [str(max(1, round(h * scale))), str(max(1, round(w * scale)))]
                subprocess.run(["sips", "-s", "format", "jpeg", "-s", "formatOptions", "88", "-z", *size, src,
                                "--out", out], capture_output=True, check=True)
                with open(out, "rb") as f:
                    return f.read()
            except (OSError, AttributeError, subprocess.CalledProcessError):
                return b""


def collect(book, known, missing):
    """Returns the chapters, as (title, [(mark, text), ...]), and which one the story starts at."""
    names = book.chapter_names()
    chapters, waiting, start, part = [], [], None, ""
    for item in book.spine:
        path, kind, properties = book.items.get(item, ("", "", []))
        if path not in book.zip.namelist() or "nav" in properties or "html" not in kind:
            continue
        page = Page()
        page.feed(book.read(path).decode("utf-8", errors="replace"))
        page.close()
        stem = posixpath.splitext(posixpath.basename(path))[0]
        if page.body_types & SKIP_TYPES or (not page.body_types and SKIP_NAMES.match(stem)):
            continue
        paragraphs = [(m, clean(t, known, missing)) for m, t in page.paragraphs]
        paragraphs = [(m, t) for m, t in paragraphs if t or m == BREAK]
        if not any(t and m != HEADING for m, t in paragraphs):
            waiting += paragraphs  # only a heading, such as "Part One", which goes with the next chapter
            part = clean(names.get(path, ""), known, Missing()) or " ".join(t for m, t in paragraphs if t)
            part = re.sub(r"^[IVXLC]+: ", "", part)
            continue
        heading = " ".join(t for m, t in paragraphs[:3] if m == HEADING)
        title = clean(names.get(path, ""), known, Missing()) or heading or f"Part {len(chapters) + 1}"
        if re.fullmatch(r"[IVXLC]+|\d+", title):
            title = f"{part}, {title}" if part else f"Chapter {title}"
        if start is None and "bodymatter" in page.body_types:
            start = len(chapters)
        chapters.append((title, waiting + paragraphs))
        waiting = []
    return chapters, start or 0


def count_words(text):
    return len(WORD.findall(re.sub("[\x01-\x03]", "", text)))


def fit(text, size):
    """As much of the text as fits in size bytes, with a zero byte after it."""
    return text.encode()[:size - 1].decode(errors="ignore").encode()


def convert(path):
    """Converts an EPUB. Returns its id (the file's name on the SD card), the .BOK data, and facts about it."""
    missing = Missing()
    known = letters()
    book = Book(path)
    chapters, start = collect(book, known, missing)
    table, texts, offset, first = [], [], 0, 0
    for i, (title, paragraphs) in enumerate(chapters):
        if i == start:
            first = len(table)
        parts, size = [[]], 0
        for mark, text in paragraphs:
            line = (mark + text + "\n").encode()
            if parts[-1] and size + len(line) > MAX_CHAPTER:
                parts.append([])
                size = 0
            if len(line) > MAX_CHAPTER:
                raise ValueError("one paragraph is too long")
            parts[-1].append(line)
            size += len(line)
        for n, part in enumerate(parts):
            data = b"".join(part)
            name = title if n == 0 else f"{title} ({n + 1})"
            table.append(CHAPTER.pack(offset, len(data), count_words(data.decode()), fit(name, 60)))
            texts.append(data)
            offset += len(data)
    if not table or len(table) > MAX_CHAPTERS:
        raise ValueError("no chapters found" if not table else "too many chapters")
    text, cover = b"".join(texts), book.cover()
    title = clean(book.title, known, missing) or os.path.splitext(os.path.basename(path))[0]
    author = clean(book.author, known, missing)
    words = sum(CHAPTER.unpack(c)[2] for c in table)
    header = HEADER.pack(MAGIC, VERSION, words, len(text), len(cover), len(table), first, fit(title, 120),
                         fit(author, 80))
    book_id = f"{zlib.crc32(f'{title}|{author}'.encode()):08X}"
    info = {"title": title, "author": author, "words": words, "chapters": len(table), "cover": len(cover),
            "starts_at": fit(CHAPTER.unpack(table[first])[3].rstrip(b"\0").decode(), 60).decode(),
            "missing": dict(missing)}
    return book_id, header + b"".join(table) + cover + text, info


def describe(info):
    line = f"{info['title']}, by {info['author'] or 'unknown'}: {info['words']:,} words in {info['chapters']} chapters"
    if not info["cover"]:
        line += ", with no cover"
    if info["missing"]:
        shown = ", ".join(f"{c} (U+{ord(c):04X}) {n} times" for c, n in sorted(info["missing"].items()))
        line += f". The Watcher shows ? for: {shown}"
    return line


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("epub", nargs="+")
    p.add_argument("-o", "--out", default=".", help="the folder to write to (default this one)")
    args = p.parse_args()
    failed = False
    for path in args.epub:
        try:
            book_id, data, info = convert(path)
        except (OSError, KeyError, ValueError, StopIteration, ET.ParseError, zipfile.BadZipFile) as e:
            print(f"Could not convert {path}: {e}", file=sys.stderr)
            failed = True
            continue
        out = os.path.join(args.out, book_id + ".BOK")
        with open(out, "wb") as f:
            f.write(data)
        print(f"{out}: {describe(info)}")
    sys.exit(failed)


if __name__ == "__main__":
    main()
