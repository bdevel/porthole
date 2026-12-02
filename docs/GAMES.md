# Games

Five original games for the Watcher. Each game starts with a screen that says what its controls are. When it starts, is paused or is over, there is a choice, such as **Play** or **Exit**: turn to choose and click, or tap one. Exit goes back to the list.

## Night Drive

<img src="screenshots/night-drive.png" width="200" alt="Night Drive">

Turn or drag to steer up and down, and stay clear of everything else. You have three cars, and passing something closely is worth 25 points. Coins are worth 50. Oil is not a crash, but it slows the car down for a moment, and you cannot steer until you are off it. The dots along the bottom edge show your speed, which climbs steadily and reaches 100 mph after about a minute without a crash. Click to pause.

## Animal Pairs

<img src="screenshots/animal-pairs.png" width="200" alt="Animal Pairs">

A memory game. Tap a tile to turn it over, or turn to choose one and click. Find all 8 pairs in as few tries as you can. Hold to pause.

## Sheepdog

<img src="screenshots/sheepdog.png" width="200" alt="Sheepdog">

Turn to run the dog round the edge of the field, or touch anywhere and it runs there and follows your finger. Sheep walk away from it, so get behind them and send them through the gate into the pen before sunset. The time left is at the bottom. Tap the dog or press the knob to bark, which moves every sheep, hurries cows, turns horses round and wakes pigs (the collar is red when the dog is ready). Each day is a new scene, with hay bales, woods, pigs, cows, a horse, a pond or slippery snow. Pigs like to nap in the gate. Chickens fly off when they are scared, and startle the sheep they pass. The dog chases rabbits (which always get away) unless you bark in time, for 5 points. The black sheep goes its own way and is worth 30 points instead of 10. A wolf scatters sheep, and lets some out if it gets to the gate. Run or bark near it to chase it off, for 15 points. Nothing is ever hurt. Hold to pause.

## Hummingbird

<img src="screenshots/hummingbird.png" width="200" alt="Hummingbird">

Turn or drag to fly up and down. Put the beak in an open flower and the bird hovers and sips until the flower is empty or closes. Bigger flowers hold more nectar, shown by the drops above them. Later on the flowers sway, so follow them. Fly over fences and bushes, under willow branches, and round bees, which keep coming while you hover. Bumping into something costs energy. Streaks of wind show which way a gust is about to push you. Another hummingbird comes to empty flowers before you get there. Reach its flower first and it leaves, for 15 points. The more energy the bird has, the faster it flies, with lines behind it when it is fast. Emptying flowers one after another multiplies the points (up to 5 times), but leaving one half full or bumping into something starts again from 1. The dots along the bottom edge are the bird's energy, and it goes home for a nap when they run out. Click to pause.

## Geode

<img src="screenshots/geode.png" width="200" alt="Geode">

A calm game with no way to lose. Fill caves with falling clusters of crystals. Turn to move, press to rotate, and hold to make one fall faster (keep holding for 2 seconds to pause). On the screen, drag sideways to move, tap to rotate, swipe down to drop and swipe up to pause. There are 8 clusters, which fit together well, and each is always the same color. Ones with somewhere neat to go come more often, and they fall at the same speed in every cave. The beam of light shows where the cluster will land, and the next one is on the right. Each cave starts with a flat bed of crystals with a gap to fill. A row shatters when every open space in it is full, and a spark shatters everything round it. Whenever something shatters, all the crystals settle, which fills gaps and can start a chain worth more points. At any other time, they stay where they landed. If they pile up too high, the cave gives way: the lowest ones crumble, and the rest settle. Clear enough rows to break through to the next cave. The six caves have different floors, and come round again after the last. Your best score is saved whenever you pause, finish a cave or leave. While you play, pressing twice rotates twice instead of going home.

## Adding a game

To add a game, write a `game_t` (see `examples/speech_recognize/main/games.h`) and list it in `examples/speech_recognize/main/app_games.c`.
