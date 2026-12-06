# Chahar Toranj · چهار ترنج

Chahar Toranj means *Four Medallions*. It is an unofficial implementation of the card game Tichu, with trainable AI opponents and a Persian illustrated deck. The game was designed by Urs Hostettler and published by Fata Morgana Spiele. [About the original game](https://urs.fatamorgana.ch/tichu.html)

## Play at the table

On Windows, open the repository in Visual Studio, select the **release** CMake preset and choose **ChaharToranj.exe** as the startup target. For a shared copy, extract the entire **ChaharToranj-Windows-x64.zip** and open **ChaharToranj.exe**. Click **Deal me in** to sit at South. Darius is your partner at North. Cyrus plays at East and Xerxes at West. Choose a 500- or 1,000-point match.

| Card | Persian | Original name | How it plays |
| --- | --- | --- | --- |
| Ārezu | آرزو | Mahjong | The holder leads. Playing the wishing tree lets you wish for a rank. Players must fulfill the wish when legally possible. |
| Simurgh | سیمرغ | Phoenix | The mythical bird is a wildcard worth −25 points. Its played value appears on the table. |
| Azhdahā | اژدها | Dragon | The dragon is the highest single. Give the trick it wins to an opponent. |
| Yār | یار | Dog | The saluki, your companion, gives the lead to your partner. |

**Peymān** (پیمان, *pledge*) is the promise to go out first, called Tichu in the original game. It stakes 100 points. **Grand Peymān** is pledged after seeing only the first eight cards and stakes 200.

Click cards to select them, then click **Play cards**. **Change meaning** cycles through legal interpretations of the same cards, including alternate Simurgh ranks. When you hold a bomb, click **Bomb** just left of **Pass** to use it on your turn. The button stays in that spot during other players’ turns so you can interrupt. A single legal bomb plays immediately at the next opportunity. With several legal bombs you choose which to play. Ignoring the button lets play continue.

Click **Suggest** for the highest-rated available AI’s decision from your seat, whichever opponents you chose. It highlights whether to call or skip Grand Peymān and Peymān. During the exchange it fills one card for each recipient. On your turn it selects the exact play, including the Simurgh’s meaning, or highlights **Pass**. If the AI would also call Peymān, the confirmation reads **Play + Peymān** or **Pass + Peymān**. You can change the cards, toggle the call, or clear the suggestion before confirming. **Suggest** also covers Ārezu wishes and Azhdahā gifts. During another player’s turn it can pause at your next eligible bomb or call decision when you request advice.

Click **Speed / Normal** once for **Slow**, which doubles the time between plays and the time to react with a bomb. Click again for **Fast**, then once more to return to **Normal**. Fast keeps a brief bomb reaction window.

When anyone calls Grand Peymān or Peymān, play pauses for about two seconds. The table dims, a banner names the caller and their team, and gold rings spread from their seat. A bell chimes for Peymān, and a gong sounds under the chime for Grand Peymān. **Sound on** in the header mutes the call sounds. The caller's seat then carries a gold tag for the rest of the round, and your hand gets a gold frame after your own call. **Round calls** on the scoreboard keeps every call visible, and each exchange recipient who called has their call beside their name. After you confirm the exchange, cards travel between seats in three waves of about 1.3 seconds each. Each wave rests briefly once the cards land, and the status line names who you give to and receive from. Your gifts and receipts travel face up, and the other transfers travel face down. The animation follows the selected speed and pauses while you read the rules or poems. The Ārezu holder then leads. Beside **Your hand**, each sender’s name appears above the card they gave you.

The carpet shows the current combination. A gold highlight marks the name of the player who laid it, or **Your hand** for your own play. A turquoise outline marks the bot whose turn it is. The scoreboard's **Recent plays** keeps the combination descriptions and passes.

When someone plays Yār, the saluki appears on the table. The **Yār played** line on the scoreboard records who played it and, when the round continues, who received the lead.

Each Ace carries a verse by Hafez, printed directly on the paper in its suit’s ink. Open **Ace poems** above the table to read all four complete couplets in Persian with English translations. **Back to table** or **Esc** returns to your hand. [View the poems](gui/assets/ace-poems-preview.png).

Open **Bots** in the lobby to choose **Best rated**, a specific network width, or **Classic**. Each width represents its champion across training runs. The list shows game Elo from a league in which every champion, Classic and the hand planner play each other on duplicate deals. The hand planner is fixed at 1500. At the table, trained bots also search, as described below. With the search, the width-512 champion wins about 60% of rounds against itself without it. The menu therefore adds 177 Elo to trained bots. All three bots use your selection for the match. To start with a particular file selected, run `ChaharToranj.exe --model path/to/best.bin`.

You get an Elo rating on the same scale, shown in the lobby beside **Deal me in**. After every round against rated bots, winning raises it and losing lowers it. A tie counts half. The change depends on how likely that result was given your rating and the bots'. A win against stronger bots earns more, and a loss against them costs less. Your team counts as the average of you and your partner, so a round shows only half of your skill, and card luck decides many rounds. A new rating starts at 1500 and moves fast. It shows **provisional** until its 95% range is narrower than about ±200. After that, a round usually moves it by one or two points, and the lobby shows the 95% range. The estimate keeps about the last 1,300 rounds in view, so it follows your progress. Rounds in which you use **Suggest** stay unrated, and so do matches against bots without a rating. The round and match screens show your rating and its change. It is saved after every rated round in `%APPDATA%\Chahar Toranj\player-rating.txt`. Delete that file to start over.

The trained bots and **Suggest** search on every turn that offers a choice. They take the network's four best plays, plus going out and passing where those are legal. Each of these is played to the end of the round on up to 64 possible allocations of the hidden cards, with the network playing all four seats. Each allocation respects the visible cards, hand counts, and public evidence from mandatory wishes. A searched play replaces the network's play only if it scores higher on the same allocations by at least two standard errors. When the hidden cards are fully determined, the best result counts directly. Before a bot plays its first card, it also plays the round out on 64 allocations with and without a Peymān call. The search changes the network's decision under the same two-standard-error rule. The rollouts run on all processor cores, on a separate thread, so the table keeps responding while a bot thinks. A move takes about a seventh of a second on a six-core laptop. The trained model chooses Grand Peymān and the early Peymān before the exchange, the three exchange gifts, the wish and the Azhdahā gift without search.

## Self-play and training

Run **ChaharToranjConsole.exe** for four-bot console self-play. Enter a point limit, or press Enter for 500. Use `ChaharToranjConsole.exe --log` for a post-game replay or `ChaharToranjConsole.exe --profile` for an automatic 10,000-point match. The **profile** preset builds headlessly.

To build just the console executable from a Visual Studio Developer PowerShell:

```powershell
cmake -S . -B out/build/headless -G Ninja -DCMAKE_BUILD_TYPE=Release -DTORANJ_BUILD_GUI=OFF
cmake --build out/build/headless --target ChaharToranjConsole
.\out\build\headless\ChaharToranjConsole.exe --profile
```

Use `ChaharToranjConsole.exe --model FILE` for console self-play with a trained checkpoint. Jointly trained models score legal plays, passes, bombs, exchanges, Peymān, Grand Peymān, Ārezu wishes and Azhdahā gifts using the acting player's knowledge. The original `models/move-v1.bin` controls plays, passes and bombs, and its bots always give the Azhdahā trick to the next opponent.

To continue training from the bundled model, build the **ToranjAI** release target, then run the following from the repository root in PowerShell.

```powershell
.\training\train.ps1 --init models/move-v1.bin --run out/my-joint-run --iterations 8
```

The trainer fits all decision types in each generation, writes the run's best checkpoint to `out/my-joint-run/best.bin` and tests promoted checkpoints against the shared champion for their width. Use `--resume --run out/my-joint-run --iterations 16` to extend the run. Fresh networks default to one hidden layer of 128 neurons. Use `--width 256 --layers 2` for two hidden layers of 256 neurons each. The guide explains how to add layers to a trained checkpoint, import earlier runs and compare champions. [Training guide](training/README.md)

For a custom driver, attach a `MovePolicy` with `Game::set_move_policy` to control just the plays, or a `PlayerController` with `Game::set_controller` for every decision. `Game::play_to(limit)` returns the final standings. [Controller interface](include/player_controller.h)

<details>
<summary>Table artwork</summary>

The slim scorecard uses the deck’s illuminated paper and the same medallions as the number cards. Widening the window gives the lapis playing surface and your hand more room. The turquoise dragon appears on the Azhdahā card, in the lobby and on the Windows icon. [View the table](gui/assets/table-preview.png).

<details>
<summary>Player emblems and ImageGen prompts</summary>

The built-in ImageGen tool used the shared prompt below for the original set. The Cyrus entry records the edit prompt used for the new badge.

> Use case: stylized-concept. Asset: a single round player emblem for a Persian illuminated card table game, readable at 40 pixels. Face-on circular cloisonné seal, flat dark enamel field, one bold warm-gold silhouette, narrow double gilt rim with four tiny pearl studs. Achaemenid relief simplified by a Persian manuscript illuminator, restrained engraved detail. The perfect disk fills 90% of a square canvas with fully transparent space outside its rim. No letters, inscription, drop shadow, label, or modern insignia.

| Emblem | Subject prompt |
| --- | --- |
| [Cyrus](gui/assets/cyrus-emblem.png) | Edit the supplied Cyrus player badge for Chahar Toranj. Keep the circular double gold rim, four small pearl studs, deep madder-red enamel field and transparent exterior. Replace the tomb with one gently curved gold cypress sprig, with a single stem and a few bold sprays of fine scale leaves. Center the sprig with clear red space around it. Match the engraved Persian miniature style and make the silhouette readable at 40 pixels. Square canvas, no lettering. |
| [Darius](gui/assets/darius-emblem.png) | Darius: an ancient Persian royal archer in the kneeling-running pose of a daric coin, one clearly curved bow drawn forward, side profile, prominent crenellated crown. Deep peacock-teal enamel. |
| [Xerxes](gui/assets/xerxes-emblem.png) | Xerxes: a single bearded, human-headed winged bull in profile with one great upswept feathered wing, inspired by the Persepolis gateway guardian. Deep lapis-blue enamel. |

Cyrus’s sprig draws on the cypresses in Persian garden carpets. Darius’s archer draws on Persian darics and Xerxes’s winged bull on the guardians of Persepolis. [A garden carpet at The Met](https://www.metmuseum.org/art/collection/search/448423) · [Daric in the Museo Casa de la Moneda](https://riull.ull.es/xmlui/bitstream/handle/915/22124/TdE_9_%282018%29_03.pdf?sequence=1) · [University of Chicago excavations at Persepolis](https://oi.uchicago.edu/sites/default/files/uploads/shared/docs/oic21.pdf)

</details>

Each suit has its own floral corners and colored left border, visible even when the cards overlap. Number cards carry Western corner ranks and Persian center numerals. Simurgh is the mythical bird, Yār a saluki and Ārezu a garden cypress. Each special carries its Latin and Persian names. [View the deck](gui/assets/deck-preview.png).

The twelve court portraits are individually painted. The Kings’ crowns draw on motifs recorded on Sasanian coins. Shapur I wore battlements, Narseh stylized leaves and Bahram I sun rays. A coin of Bahram IV shows a pair of wings with a central crenellation and globe. [Encyclopaedia Iranica on Sasanian crowns](https://www.iranicaonline.org/articles/crown-ii/). [Bahram IV’s silver drachm at The Met](https://www.metmuseum.org/art/collection/search/322363).

| Suit | Jack | Queen | King |
| --- | --- | --- | --- |
| Lapis blue | Astronomer with a brass astrolabe | Pearl-edged headdress and dark braids | Shapur I |
| Emerald green | Musician with a tanbur | Leaf diadem and jasmine | Narseh |
| Madder red | Scribe reading a book | Crimson cap, silver-streaked hair and a rose | Bahram I |
| Charcoal black | Falconer with his bird | Silver hair and a low gold diadem | Bahram IV |

[See all twelve court cards and the four Aces](gui/assets/court-preview.png).

<details>
<summary>ImageGen prompts for the twelve court portraits</summary>

The built-in ImageGen tool used the shared brief below, followed by the corresponding rank brief. Each image contains the four suits in deck order.

> Create a single game-ready 2 by 2 sprite atlas on a perfectly square canvas, four separate painted Persian manuscript portrait cutouts on genuine transparent alpha. These are original miniature playing-card illustrations in the same coordinated edition. Imagine jewel-colored opaque gouache, precise dark sepia Persian ink contours, burnished antique gold, delicate textile embroidery and the flat, graceful illustrative modeling of a hand-painted Persian manuscript. Attractive highly legible faces, varied skin tones, expressive dark eyes. Aim for a simple strong graphic silhouette and broad clear shapes that remain easy to see when a whole portrait is only 56 pixels high. Each cell contains exactly one compact upper-bust portrait, from the full headgear to mid-chest, with large head relative to shoulders, and the lower sides tapering inward into a clean softly curved lower contour. The figure, costume, and objects are opaque; all space surrounding the isolated watercolor silhouette is fully transparent right to its contour. No card, panel, oval background, halos, scene, filled square, tiles, medallion, border, shadow, checkerboard, text, numbers, labels, calligraphy or dividing lines. Keep all four figures at the same scale, equally spaced at the four cell centers, top-left (25%,25%), top-right (75%,25%), bottom-left (25%,75%), bottom-right (75%,75%), each fully contained in its own quadrant with a clean generous gap. Every portrait must have a different, individual face, age, pose, hair and silhouette. Keep headgear and small held objects completely in frame. Each costume has a single dominant suit color, offset with warm parchment and gold detailing.

[Jacks sprite sheet](gui/assets/court-jacks.png)

> The four JACKS are four different male members of an imagined Persian royal court, with humble caps or headwraps and no royal crowns. UPPER LEFT, lapis BLUE: a youthful clean-shaven court astronomer with warm olive skin and dark wavy fringe, narrow cobalt cap, three-quarter left gaze, lifting a small circular brass astrolabe high against his blue chest. UPPER RIGHT, emerald GREEN: a lively young broad-faced tan musician with dense black curls, a small green headwrap with his curls showing, looking right, gripping a compact honey-wood tanbur lute whose neck points up beside his face. LOWER LEFT, madder RED: an older court scribe with a narrow face, greying swept moustache and close crimson cap, reading a small open ivory book tucked high under his red sleeves. LOWER RIGHT, CHARCOAL BLACK and gilt: a sharp-featured moustached middle-aged falconer in profile facing inward left, black felt hunting cap, a little tawny falcon at his left shoulder on his high glove, clear open gap between the bird and man's face. Keep each prop within the shoulders and give each man an identifiable silhouette.

[Queens sprite sheet](gui/assets/court-queens.png)

> Four QUEENS, all four confident Persian royal women, with an entirely different individual face and headwear for each suit. UPPER LEFT, lapis BLUE: a mature long-faced olive-skinned queen with two long black braids, tall narrow pearl-edged lapis headdress and pearl tassels, three-quarter left, gown rich blue and ivory. UPPER RIGHT, emerald GREEN: a warm deep-brown-skinned young queen with a broad round face, full black curls, open low gold diadem with a single green leaf ornament, forest-green embroidered mantle, small cluster of ivory jasmine held at collar; she turns to the right and smiles slightly. LOWER LEFT, madder RED: an angular middle-aged russet-haired queen with a silver streak and broad circular crimson court cap, short pearl fringe, red and gold high collar, shown in a handsome right profile with a red rose at her chest. LOWER RIGHT, CHARCOAL BLACK and gilt: an elderly queen with a dignified lined face, silver-white hair in a large braided bun, small low black velvet and gold diadem, onyx robe with bold gilt edging, three-quarter left meeting the viewer’s eye. A family of Persian manuscript queens, never modern, no European crowns; unmistakably different ages, head and face shapes and poses.

[Kings sprite sheet](gui/assets/court-kings.png)

> Four different Persian KINGS, inspired by specific Sasanian coin crowns. Give each king an extremely distinct, readable crown silhouette, not European crowns. UPPER LEFT, lapis BLUE: Shapur I, a broad-shouldered ruler with a square black curled beard, dark brow and a leftward three-quarter gaze. His prominent GOLD MURAL CROWN has heavy squared stepped battlements like a small city wall with a single round fabric-covered ball rising from its middle; rich cobalt-blue robe. UPPER RIGHT, emerald GREEN: Narseh, older oval face, narrow salt-and-pepper beard, turned toward the right; his distinct gold and green crown is a fan of THREE OR FIVE HIGH STYLIZED ROUNDED LEAVES like upright palmettes, green mantle. LOWER LEFT, madder RED: Bahram I, energetic dark auburn-bearded ruler with a prominent arched nose seen in right profile, deep red robe, wide gold and crimson crown with a fan of LONG STRAIGHT SUN RAYS like a sunburst, not leaves; a compact red globe at base of rays. LOWER RIGHT, CHARCOAL BLACK and gilt: Bahram IV, older silver-bearded king shown nearly head-on slightly turned left; his hallmark gold crown is TWO BROAD SWEPT FEATHERED BIRD WINGS, one crenellated element and a small central globe, very visibly a pair of wings, his robe deep charcoal and gold. Long diadem ribbons may rise just behind a shoulder. Show all crowns complete with space above, distinctive beard shapes and eye lines. No floating symbols, no weapons, no modern insignia.

</details>

The Ace inscriptions follow the Persian text in Ganjoor’s edition of Hafez. The English renderings were written for the game.

| Ace | Image in the couplet | Text |
| --- | --- | --- |
| Blue | The dawn breeze and a world growing young again | [Ghazal 164, couplet 1](https://ganjoor.net/hafez/ghazal/sh164/) |
| Green | The tree of friendship | [Ghazal 115, couplet 1](https://ganjoor.net/hafez/ghazal/sh115/) |
| Red | The nightingale telling its story to the breeze | [Ghazal 130, couplet 1](https://ganjoor.net/hafez/ghazal/sh130/) |
| Black | Treasuring a happy moment | [Ghazal 65, couplet 2](https://ganjoor.net/hafez/ghazal/sh65/) |

The built-in ImageGen tool generated the four special-card miniatures with this shared prompt and their individual subjects below.

> Use case: stylized-concept. Single illustration for a Persian miniature–inspired playing-card deck. Square canvas with genuinely transparent background. An illuminated manuscript painter's gouache drawing: pools of saturated lapis blue, turquoise, old gold and madder red, confident near-black fine outlines, matte painted color, sparing floral detail. Clear bold silhouette and large shapes readable when reduced to a 60-pixel playing-card vignette. Center the complete illustrated motif, nearly filling the square with a slim clear margin on all sides. No lettering, typography, numerals, card frame, scenery, backdrop, shadow or mockup.

| Artwork | Subject prompt |
| --- | --- |
| [Simurgh](gui/assets/simurgh.png) | The Simurgh of the Shahnameh, the Persian phoenix. One magnificent mythical bird in a compact curved flight pose, head turned in profile upper left with a strong hooked gold beak and a little jeweled crest. Sweeping raised turquoise and lapis wings, a curling fan of long madder, orange and old-gold ribbon tail feathers making a crescent around its body. A fully visible fantastic bird, proud, graceful, recognizable at playing-card size. No flames. |
| [Azhdaha](gui/assets/azhdaha.png) | A Persian azhdahā, a dragon from a Shahnameh-inspired manuscript. One sinuous wingless turquoise-scaled Iranian dragon curled into a compact rosette shape, snarling profile with curled horns, ivory teeth, a gold-and-madder flame-like mane along the back, forceful foreclaws, curling tail. Make the head large and legible, slightly left of center near the top; coiled sculptural body below. A dramatic but elegant illustration for the optional Dragon card, no human figures. |
| [Saluki](gui/assets/saluki.png) | A single Persian saluki hunting hound, elegant and instantly recognizable as a dog. Seated in profile looking left, long tapered muzzle lifted, long dark russet feathered pendant ears, sandy ivory fur, a graceful curled plume tail and an understated turquoise collar with one gold medallion. A few broad sculpted painted shapes for the body. Complete figure including paws and tail, generous head scaled for a tiny card, light fur legible on cream paper. |
| [Cypress](gui/assets/cypress.png) | A single elegant Persian garden cypress as the emblem of the Mahjong card. One densely foliated, tapered cypress with a gently bending tip. Delicate but distinct tiers of dark turquoise and pine-green foliage, a few bright gold branches, a slim golden trunk. At its foot two low madder-red garden flowers on a tiny gold earthen mound. A compact iconic tree with a broad lower silhouette and a single rising tip. Strong dark foliage that will read against cream paper. |

The built-in ImageGen tool used the following prompt for the [playing carpet](gui/assets/carpet.jpg).

> Use case: stylized-concept. Asset: a full-bleed rectangular woven Persian game table carpet texture, very wide horizontal 2:1. Directly overhead flat and orthographic, completely filling the frame with crisp straight outer borders to all four edges. The central 80 percent of the width and height is a quiet deep night-lapis blue field, subtly mottled wool, open and UNDECORATED to receive playing cards and menu text. Design the perimeter with a slim, beautifully articulated hand-knotted Persian floral Herati vine and rosette ribbon in indigo, restrained turquoise, aged gold and tiny madder/coral accents, between two finer gold guard stripes. Floral corner spandrels stay tight to the perimeter. Refined Persian manuscript color, subtle tactile fiber, clean symmetric border, rich material, readable at 840 by 410 pixels. No central medallion, no central illustration or all-over pattern, no text or lettering, no furniture, no perspective, no outside margins, no tassels, no cast shadows.

The built-in ImageGen tool also generated the [illuminated card paper](gui/assets/illuminated-paper.jpg) and the [floral divider](gui/assets/floral-divider.png) from these prompts.

> Use case: stylized-concept. Production background texture for the FRONT of a Persian illuminated-manuscript playing card. Exactly one flat portrait 2:3 rectangular pattern, orthographic and FULL BLEED to every image edge; no card silhouette, shadow, mockup or surrounding scene. The entire central field is visibly medium honey-ochre / tea-stained apricot parchment, like burnished saffron paper (#DDBB84), warm muted and luminous with delicate paper grain, without pale white areas or dark patches. Make an expertly drawn Persian tazhib margin: lapis and turquoise split palmettes and sinuous antique-gold vines, tiny madder-red khata'i rosettes. The TOP RIGHT and BOTTOM LEFT corners each have a richly colored intricate triangular illuminated floral spandrel, occupying about 24% of the width and 20% of the height. The top-left and bottom-right index areas stay open ochre. Join the corners with delicate narrow ruled gold and dark teal guard lines close to all edges. Flat, open central 72% for actual game illustrations and lettering to be added later. The border must read when printed on a small card. No central ornament, no letters, numbers, calligraphy, portraits, political or religious emblems or symbols.

> Use case: stylized-concept. Single isolated, horizontally symmetrical Persian manuscript illumination divider, a wide low horizontal floral ornament for a game interface, drawn in traditional tazhib gouache and gold leaf. Composition like a long and slender shallow arabesque arch: one small madder-red rosette at center, paired turquoise and lapis split palmettes with winding fine antique-gold stems, smaller blossoms and pointed leaf tips tapering all the way to each end. Strongly horizontal, almost straight, ideally 5:1 motif proportion, spanning the whole width and centered vertically. Sufficient weight in the painted strokes to stay legible at 150–220 pixels across. The entire motif is on genuine transparency with clean cutout edges; transparent space above and below is fine. No opaque band, parchment, rectangular panel, shadow, simulated backdrop, lettering, figures or political/religious emblems.

The built-in ImageGen tool used the original illuminated paper as its reference for the four suit papers. [Suit artwork](gui/assets/suit-ornaments.jpg).

> Use case: stylized-concept. Asset: one flat four-suit ornament proof sheet for a Persian playing-card deck, a single 2 by 2 printing atlas. The attached image is the reference for the warm golden paper and traditional Persian tazhib illumination. Draw FOUR matched blank card papers, exactly aligned to fill the four equal quadrants edge to edge, top left LAPIS BLUE, top right LEAF EMERALD GREEN, bottom left MADDER CRIMSON RED, bottom right CARBON BLACK. The overall canvas is portrait 2:3; each quadrant itself a 2:3 portrait card. Each card's edges touch its quadrant boundaries with no gutters, spaces, rounded corners or exterior shadow: this is uncut, orthographic print artwork.
> Keep the reference's honey parchment field and fine gilded Persian floral craft, making the suit colors much quicker to read in an overlapping hand. On each card use its own saturated suit color for a continuous clearly visible enamel border, particularly a colored vertical binding on the left around 4 to 5 percent of card width, and a rich triangular upper-right and lower-left palmette illumination. Use gilt tendrils and ivory petal highlights. Each suit should read unmistakably in its own hue; green must be leaf/emerald rather than blue-green, red unmistakably carmine, black near-black charcoal rather than navy or purple. Broad simple shapes must hold their color at small size. Give the colored corner motifs a little individual character within the matching family: pointed lapis petals, curving green leaves, madder rosettes, charcoal cypress sprays. Preserve a plain parchment window inside every upper-left corner where the game prints the rank and suit, a fully quiet golden center for either a Persian numeral, a miniature portrait, or an Ace inscription, and quiet lower-right space. All four faces must be the same size. The reference's blue decoration belongs only on the blue paper. No lettering, placeholders, numerals, pips, titles, watermarks, game interface or central vignettes.

</details>
