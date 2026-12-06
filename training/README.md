# Train the Chahar Toranj AI

Each generation trains one network to score ordinary plays, passes, bomb interrupts, Grand Peymān, Peymān, exchanges, Ārezu (Mahjong) wishes and Azhdahā (Dragon) gifts. A winning joint checkpoint controls these decisions in the arena, the console and the Windows table.

## Joint checkpoint benchmark

The first 128-unit joint champion (`abe7893e`) won 856 of 1,024 full matches to 500 against the previous 96-unit move-only champion (`f275d591`). It played both team assignments on 512 fresh match seeds starting at 3870111955. Its win rate was 83.6% with an approximate paired 95% interval of ±2.2 percentage points.

This 128-unit checkpoint inherited the fitted strategic projection from generation four of `joint-96-refined`. Its three wider generations retained that policy. Against the joint 96-unit champion (`075d57e1`), it averaged −0.9 ± 3.9 points per round over 2,048 fresh deals played on both sides starting at seed 3870211955. Both widths showed similar strength in that comparison.

## Original move-only checkpoint

Two trained partners played 2,048 full matches to 500 points against each opponent. Both teams took each seating on 1,024 fresh seeds. The hand planner chooses moves using the number of combinations needed to empty the hand, partner control and threats from opponents.

| Opposing team | Matches won | Win rate (95% interval) | Mean final point margin (95% interval) |
| --- | ---: | ---: | ---: |
| Classic bots | 2,048 / 2,048 | 100% (99.6–100%) | +635.3 ± 4.6 |
| Hand planner | 1,716 / 2,048 | 83.8% (82.3–85.3%) | +293.5 ± 11.2 |

The 96-unit model has 45,789 parameters. On an i7-9750H CPU it took 0.043 ms on average and 0.204 ms at the 95th percentile to score a decision with multiple legal choices. Across 8,192 rounds, a 256-unit experiment gained 0.7 ± 2.3 points per round against its 96-unit parent. The smaller network was selected for the final training run.

The training target is the round's team score margin. The full-match benchmark measures how that objective performs over a game. Human and external AI opponents have yet to be evaluated. The model record includes the checkpoint hash, training settings, separate checkpoint-selection results and held-out round results. [Model record](../models/move-v1.json)

## Run it

From a Visual Studio Developer PowerShell at the repository root, build the release targets.

```powershell
cmake --preset release
cmake --build --preset release --target ToranjAI ChaharToranj ChaharToranjConsole
```

Python with NumPy is needed for training. The Windows launcher finds an installed Python with NumPy. To install the training dependency in a Python environment, run `python -m pip install -r training/requirements.txt`. On Linux or macOS, run `python training/train.py` with the same arguments and supply the path to the compiled `ToranjAI` with `--engine`.

```powershell
.\training\train.ps1 --init models/move-v1.bin --run out/my-ai --iterations 8
.\training\train.ps1 --run out/my-ai --resume --iterations 16
.\out\build\release\ChaharToranj.exe --model out/my-ai/best.bin
```

The first command starts a run from the shipped weights. The second resumes it with a total target of sixteen generations. If you interrupt a run at generation five of eight, use `.\training\train.ps1 --run out/my-ai --resume --iterations 8` to finish the original eight. The trainer reloads the saved settings and reuses the interrupted generation's sample file when it is complete. The third command opens the table with **Custom** already selected. The console accepts the same checkpoint with `ChaharToranjConsole.exe --model FILE --profile` or `--log`.

Both training commands run headlessly. Add `--device cuda` to fit the network on a supported NVIDIA GPU with CuPy.

To train a wider model, start a new run from your current best checkpoint. This example uses 256 hidden units and a fresh sequence of deals.

```powershell
.\training\train.ps1 --init out/my-ai/best.bin --run out/my-ai-256 --width 256 --seed 8249 --iterations 8 --device cuda
```

Widening copies the trained weights and gives the new hidden units zero output weights, preserving the starting policy. Fresh networks default to 128 units. Choose a power of two up to 1,024 for new widths, such as 64, 128, 256, 512 or 1,024. Existing runs and checkpoints, including width 96, can continue at their original width. Omitting `--init` starts from the hand planner and random hidden features.

`--layers` counts hidden ReLU layers. Each has `--width` neurons. To train two layers of 256 neurons each, start a new run from the 256-unit checkpoint above.

```powershell
.\training\train.ps1 --init out/my-ai-256/best.bin --layers 2 --run out/my-ai-256-2l --iterations 8 --device cuda
.\training\train.ps1 --run out/my-ai-256-2l --resume --iterations 16 --device cuda
```

When you add depth to a checkpoint, each new layer starts as the identity, so every action keeps its original score. Fitting then updates the new weights along with the existing ones. Without `--layers`, a new run inherits its checkpoint's depth or starts with one hidden layer. Resuming restores the saved architecture, including one layer for runs made with older trainers.

## Width champions and lobby Elo

All depths compete for the same champion slot at a given width. The lobby shows a deeper champion as, for example, **Width 256 × 2**.

Each run keeps its own `best.bin`. Its accepted checkpoints also challenge the shared champion of the same width. They play 4,096 fresh deals in both team assignments. A challenger takes the slot when its mean round point advantage clears the approximate paired 95% confidence interval. The first checkpoint of a new width establishes that slot. You can start joint training from any previous move-only checkpoint or resume an existing run. Previous move-only champions keep their original exchange, call and wish policies when challenged. The roster records the active file hashes. [Champion roster](../models/champions/roster.tsv)

Elo comes from a league. Every champion, the Classic bot and the hand planner meet each other once on 4,096 duplicate deals. Each deal is played twice with the teams swapping hands. Card luck makes the two results move in opposite directions, so a duplicate pair has about 56% less variance than two independent rounds. A Bradley–Terry fit, the model behind Elo and the engine rating lists BayesElo and Ordo, then gives each bot a round Elo. The share of rounds a bot wins against another, with ties counting half, is `1 / (1 + 10^(−difference / 400))`. The hand planner has round Elo 0. Every match counts by its paired precision, and each new result sharpens all ratings, so no single opponent sets the scale. Lopsided scores carry little weight, because 97% wins say little about the size of a gap. When results contradict each other beyond their noise, for example A beats B, B beats C and C beats A, every interval widens by the excess. Matches of retired champions stay in the fit. The roster's game counts are all league games of that bot, including challenges it defended.

The fit uses rounds won rather than point margins, although margins are about 20% more precise per match. Margins stop adding up across large gaps. In the first league, the hand planner beat Classic by 155 points per round, while the networks' margins against both implied only about 100. A margin fit missed the results by 11.5 times their noise. Rounds won fit within their noise: chi-square 17.2 over 15 degrees of freedom.

The lobby shows game Elo for matches to 1000 points: `1500 + 2.64 × round Elo`. The factor is measured. Against its predecessor, the width-512 champion won 54.2% ± 0.7% of 16,384 rounds, which is 29 round Elo. It also won 60.9% ± 1.9% of 2,048 full games, which is 77 game Elo. The factor's own uncertainty is about ±0.6. Its margin was 17 points per round and 140 per game, so such a game lasts about eight rounds. Rating differences add up across bots. Between bots of similar strength they predict the share of games won. Larger gaps only order the bots. Classic wins about 10% of rounds against the hand planner and almost never a game, so its game Elo lies about 1,000 below the planner's.

An accepted challenger meets every league member before its rating appears, which adds a few minutes to each promotion. To print the ratings and how consistent the results are, use `show`. Use `rate` to play any missing pairing first, for example after the roster changed outside training.

```powershell
python training\champions.py show
python training\champions.py rate
```

Increase `LEAGUE_VERSION` in `training/champions.py` when the rules or the scripted bots change. Older results then stop counting.

Open **Bots** in the table lobby to see the options. League matches use the networks directly, but the table also searches. With the table's search, the width-512 champion wins 59.5% ± 1.5% of rounds against itself without it on 1,024 duplicate deals. That is 67 round Elo, or about 177 game Elo, and 48.0 ± 6.0 points per round. The table's first wider search, with 16 allocations and no call search, won 55.0% ± 1.4%, or 91 game Elo. The original endgame search alone was worth 52.6% ± 0.6% of rounds, or 48 game Elo. The menu adds the bonus to every trained bot and uses it for your own rating. Smaller networks may gain a different amount. **Best rated** selects the highest displayed Elo among trained widths, preferring the smaller width on a tie. The menu and the start of each match read the latest roster. A match keeps the weights it started with. A custom checkpoint that matches a measured champion shows its rating. Other custom files show **Unrated**.

Publication runs automatically during training. To import earlier runs saved directly under `out`, or a run in another directory, use the following commands. Repeating an import reuses the recorded decisions.

```powershell
.\training\train.ps1 --sync-champions
.\training\train.ps1 --sync-champions --run D:/ToranjRuns/my-run
```

Repository builds read the live roster. To share a standalone table, build `ChaharToranj` and copy the executable, `move-model.bin` and its adjacent `champions` directory together. The build refreshes that portable snapshot. For isolated training experiments, `--champions PATH` directs publication to a separate directory.

## What each score uses

For each decision the engine supplies the legal moves and the acting seat's filtered `GameKnowlege`. The 609 state inputs encode known card locations, hand sizes, calls, current trick, wish, first finisher, each seat's most recent play or pass, the points each seat has banked and every card each seat has played this round. Relative seat 0 is always self and seat 2 is the partner. Checkpoints saved with the earlier 381 state inputs or 133 action inputs still load: the newer inputs get zero weights, so those checkpoints keep their exact scores.

The first 93 action inputs describe the play and the remaining hand, including the physical cards, combination type, assigned Phoenix rank, bombs, partner control and opponents close to going out. An exact subset calculation finds the fewest legal combinations needed to empty the hand on uncontested leads. Joint checkpoints add 51 inputs covering the decision, recipient, candidate rank and suit, known copies, hand strength and the cost of giving away a card. An Azhdahā gift describes the candidate opponent: cards left, whether they are out or have called, their banked points and whether their partner is out. It has no handwritten preference, so the network learns whom to give the trick. Exchange gifts also cross the card with the recipient's calls, such as Yār passed to a Grand Peymān caller or to the caller's partner.

Grand Peymān sees the first eight cards. Ordinary Peymān can be learned before the exchange and before the first play. Exchanges choose a card for each recipient in turn. Later choices see the cards already set aside, and all three gifts are committed before any received cards are revealed. A player holding Ārezu can choose any ordinary rank or skip the wish.

The network computes the state projection once per decision. For each candidate, it adds the action projection and applies ReLU to form the first hidden layer. Each additional hidden layer applies its learned matrix and bias followed by ReLU. The scalar score combines the last hidden layer's output with a direct linear connection from the candidate action. Differences between scores are trained in units of 100 team-margin points. The joint policy also takes an immediately available double victory and declines a declaration once another player has already finished first.

When upgrading a move-only policy, the trainer first tests the same move weights with starting preferences for exchanges, calls and wishes. This comparison uses at least 2,048 fresh deals in both team assignments. If it passes, `joint-start.bin` becomes the incumbent. Fitted updates then have to beat that starting strategy on fresh deals.

## Continuous training

`training/selfplay.py` trains without generations or gates. The engine plays shard after shard with the current network at all four seats, and the learner trains on the newest results while the next shard is played. The engine always uses the moving average of the learner's weights. A choice the network starts to overrate is played in the next shards, measured and corrected, which a fit on a fixed set of comparisons cannot do for moves it never sampled.

The default `--teacher pairs` learns every decision from paired comparisons, the same rollouts the generation trainer uses. For each sampled decision the engine replays the identical deal with one alternative and records the difference in final team margins. The learner fits the difference of the two scores to it with a Huber loss and suit permutations. Sampling reserves comparisons for rare decisions, and the luck of the deal cancels within a pair, so a choice worth a few points, such as which opponent receives the Azhdahā trick, still gets a clear signal. Each shard samples `--pair-deals` deals with up to `--branches` comparisons per deal and keeps them in 16-bit form.

From the 512-unit champion, one hour of the defaults (59 shards, 966,656 comparisons, 1,856 steps on 10 engine threads and the CPU learner) played 7.0 ± 1.6 points per round better than the start over 16,384 fresh paired deals. The checkpoint from minute 48 replaced the width champion with +7.5 ± 3.2 in its duel. The Azhdahā trick went to the opponent with more cards in 99% of gifts when nobody had called, up from 49%. It went to a caller holding more cards in only 18% of gifts, down from 72%, and to the other opponent when the caller held fewer cards in 100%, up from 68%. Yār went to a Grand Peymān caller in 484 of 623 trades, up from 393 of 616. Against the classic bots the margin fell slightly, from 226.1 ± 2.4 to 220.6 ± 2.3 points per round.

The same run continued for about six hours, 241 shards in all. Its progress stopped after roughly two hours. The best checkpoint came from shard 176, and the final one played level with it: +0.4 ± 2.6 points per round over 8,192 deals. Over 16,384 fresh paired deals, the best checkpoint beat the start by 14.8 ± 1.8 points per round. It won 53.8% of rounds, which is 26 round Elo or about 69 game Elo. Over 2,048 full games to 1000 it won 60.9% ± 1.9%. The run's own check had reported +17.8 for this checkpoint. That check also chose the checkpoint, which favors lucky measurements, so a fresh measurement is the one to trust. Against the classic bots the margin rose from 226.9 to 237.4 points per round. Decisions changed as follows from the start to the final checkpoint, measured in exploration-free self-play:

- **Azhdahā:** when nobody had called, the trick went to the opponent with more cards in 93% of gifts, up from 49%. When that opponent had called, the network gave it to them in only 24% of gifts, down from 72%.
- **Yār:** in trades with a caller at the table, Yār went to the caller's partner only 50 times, down from 223. It went to the caller 636 times, up from 393.
- **Calls:** Grand Peymān calls rose from 5.7% to 11.2% of chances. Early Peymān calls fell from 7.9% to 4.6%.

The plateau suggests that this setup is close to its limit for the 512-unit network. The next steps are a league of older checkpoints as sparring partners, round returns mixed in with `--returns-every`, and more search at play time. The table's search is worth about 177 game Elo. See [What wider search gained](#what-wider-search-gained).

`--returns-every N` makes every Nth shard exploring self-play instead. Its strategic decisions also regress on the round's final margin, which reaches alternatives a pair rarely compares, such as passing Yār to the caller's partner. `--teacher returns` trains on round returns alone, as described next.

### Round returns

With round returns, the method DouZero used for Dou Dizhu, the engine picks a random legal choice with probability `--epsilon`. Every recorded decision, from plays and bombs to calls, exchanges, wishes and Azhdahā gifts, is labelled with its team's final round margin, and the learner regresses the network's score for the chosen action on that margin.

The learner adds a separate value of the position to the network's score while fitting. That head never leaves the learner: it absorbs how good a position is, so the saved network only ranks the choices within it. Checkpoints from paired training never learned that absolute level. For the first `--warmup` shards only the head learns, and the network keeps its rankings until the head has caught up. Without it, the first self-play run from the 256-unit champion fell 40.6 ± 4.2 points per round behind its start within four minutes.

`--scope strategy`, the default, lets round returns teach declarations, exchanges, wishes and Azhdahā gifts only. With `--teacher returns`, every play, pass and bomb score then stays exactly as the starting checkpoint had them. Strategic decisions move a round by hundreds of points, which single round results measure well. Choosing between two plays often changes the margin by a few points, which the noise of a whole round hides. After twelve minutes of `--scope all` from the 256-unit champion, the network played 15.0 ± 3.8 points per round worse than its start. The same run's strategic rows on the starting network gained 5.3 ± 2.7 points per round over 8,192 paired deals. In that time Yār went to an opponent's Grand Peymān caller in 597 of 618 trades, up from 448 of 873, and the Azhdahā trick went to the opponent with more cards in 61% of gifts, up from 49%. Paired comparisons remain the better teacher for plays.

From the 512-unit champion, 26 minutes of `--scope strategy` ended level with the start at −1.1 ± 3.4 points per round. Yār went to a Grand Peymān caller in 559 of 600 trades, up from 393 of 616, but the Azhdahā trick went to the opponent with more cards in only 31% of gifts, down from 47%. With two choices the network nearly always picks its favourite, so exploration rarely measures the other one, and a gift worth a few points drifts with the noise. Large mistakes such as passing Yār to a caller's partner are corrected. Close choices need paired comparisons, which play out both options on the same deal.

### Running

```powershell
.\training\selfplay.ps1 --init models/champions/width-512-7614a2556b2b7766e44ad2e4e7fd62527b0e31bd4c84ad7ac9b3d9aa3b0066dc.bin --run out/paired-512 --hours 8
.\training\selfplay.ps1 --run out/paired-512 --resume --hours 8
```

A shard of round returns plays `--deals` fresh rounds and keeps a random `--keep` share of their decisions in 16-bit form. Each kind of shard has its own replay window of the newest `--buffer` rows. The learner trains on about `--ratio` times as many rows as the main teacher produced. With `--returns-every`, each step adds a minibatch of round returns to the minibatch of comparisons. Every `--eval-every` shards the current weights play `--eval-deals` paired deals against the starting checkpoint and against `best.bin`. A significant gain over `best.bin` replaces it and, unless `--no-publish` is given, challenges the width champion for the lobby. The run saves the optimizer with every shard, so `--resume` continues where it stopped. The launcher picks a Python with NumPy, as `train.ps1` does. For `--device cuda` it must also be the Python that `out/training-cuda-libs` was installed for. The `--init` file above is the width-512 champion at the time of writing. The roster names the current one. [Champion roster](../models/champions/roster.tsv)

### Speed

On a six-core i7-9750H, one engine thread plays these numbers of rounds per second:

| Players | Rounds per second |
|---|---|
| Two Classic teams | about 900 |
| Two width-96 networks | about 270 |
| Two width-512 × 2 networks | about 96 |
| Width-512 × 2 with the original endgame search | about 24 |

In continuous training the engine takes about 90% of the time. One learner step on 2,048 comparisons takes 0.17 s, about 6 s per shard.

A network scores all candidates of a decision together. On processors with AVX2 and FMA, a dedicated kernel reads each hidden layer's weights once per four candidates, in an order the processor can prefetch. The engine checks the processor at startup and otherwise keeps the portable path. Scores differ from the portable path by about one part in ten million, and the tested matches made the same moves. Compared with the previous engine, evaluation runs 13% faster on one thread and 8% faster on six. The training sampler runs 19% faster.

In a width-512 round the hidden layer still takes about 36% of the time. It is limited by memory bandwidth: only about a quarter of its inputs are active, and half of all network calls are decisions with two options. Building the inputs for calls and the exchange takes about 17%, mostly searching each new hand for its fewest combinations. Game logic takes about 20%.

## How it learns

1. Native CPU workers play independent seeded deals using a mixture of mirror self-play, the hand planner and the classic bots. Sampling reserves opportunities for rare decisions, including Grand Peymān and the single Ārezu wish. Training prints the new sample counts per decision family.
2. For each sampled pair the simulator replays the identical deal and decision prefix, changes that one choice, then plays out the rest of the round. The target is the resulting **difference in final team score margin**, including declaration points. Both inputs come from the same player's view. The eventual score supplies the training signal.
3. Minibatch Adam fits the shared network to those returns, with consistent suit permutations for augmentation. The trainer also fits a regularized linear adjustment to the strategic action features and tries updates confined to the strategic projection. Those alternatives preserve the previous card-play scores. Separate seeded games select among these updates before the promotion test. Each generation records the selected update in `run.json`.
4. Each candidate faces the incumbent on fresh deals, playing both team assignments. Promotion requires the lower end of the approximate paired 95% confidence interval for mean point improvement to exceed zero. `best.bin` always represents the accepted policy.

`--deals` sets the number of base deals per generation. `--branches` caps comparisons per deal. `--threads` controls the CPU workers and `--validation` sets the number of paired promotion deals. `--epochs`, `--batch` and `--lr` control fitting. `--schedule cosine` decays the learning rate over each fit and `--average 0.5` returns the mean weights of its final half; new runs use both, and resumed runs keep the constant rate they started with. `--selection`, `--search` and `--directions` set the budget for selecting and refining the update. Use `--help` for the command interface.

Each comparison only shows the network two of the legal choices, so a fit that predicts held-out comparisons better can still play worse: the argmax over all legal choices finds moves whose scores drifted without data. Starting from the 256-unit champion and its 393,216 on-policy comparisons, a full constant-rate fit (`--lr 0.0002`) lost 32.7 ± 1.7 points per round to its parent over 32,768 paired deals, and `--lr 0.001` lost 67.9 ± 1.8. With `--schedule cosine --average 0.5` at `--lr 0.001`, the full fit lost 15.6 ± 1.8, and the 30% step that selection can choose scored +0.9 ± 1.9 instead of −1.6 ± 1.9. Width is not the limit either: on fresh comparisons the 256- and 512-unit champions explain the same 3.9% of the return variance.

Start a new run with `--lookahead` to train on searched endgames alongside the normal self-play comparisons. Per deal the sampler can reserve one pair for a searched position, using the mean team margin across possible hidden hands. It can also reserve one Yār exchange pair when a Grand Peymān caller is eligible to receive it. The exchange target comes from replaying the two gifts and scoring the round. Selection and validation measure the resulting checkpoint with the direct scorer. A resumed run loads the sampling mode from `run.json`.

Use `--sparring CHECKPOINT` on a new run to play half the training deals against a fixed trained opponent and half in mirror self-play. In mixed deals the sampler records decisions from the learning team. The run saves the opponent as `sparring.bin` and uses that copy when you resume. Selection and validation compare the candidate with the run's incumbent on fresh deals.

The trainer stores the accepted model, individual candidate weights, generation metrics and seeds under `--run`. A restart can reuse a completed sample shard. Use `--resume` to advance the same seed sequence, or choose a new `--seed` when starting a separate run from existing weights. By default the trainer keeps the most recent three generations of comparison data for replay, including older move-only samples when resuming. Use `--replay N` to change that window or `--keep-data` to retain older samples. Each joint comparison takes about 2.5 KiB. The native sampler accepts `sample --joint` for this format.

Training and inference run on a CPU. With a compatible CuPy installation, `--device cuda` uses the GPU for fitting. Simulation and arena evaluation run on the CPU. The trainer recognizes a project-local CuPy installation in `out/training-cuda-libs` and caches compiled kernels under `out` by default. Existing `CUPY_CACHE_DIR` and `CUDA_CACHE_PATH` settings take precedence. [CuPy installation instructions](https://docs.cupy.dev/en/stable/install.html)

## Measure your model

```powershell
.\out\build\release\ToranjAI.exe evaluate --model out/my-ai/best.bin --opponent classic --deals 1024 --seed 3800000000 --limit 500
.\out\build\release\ToranjAI.exe evaluate --model out/my-ai/best.bin --opponent guide --deals 1024 --seed 3800100000 --limit 500
.\out\build\release\ToranjAI.exe evaluate --model out/my-ai/best.bin --opponent models/move-v1.bin --deals 1024 --seed 3800200000 --threads 1 --timing
```

Each seed is played twice with the model and opponent swapping teams. `--limit 500` plays full matches. Omitting it plays individual rounds. The output includes wins, ties, mean score margin, and approximate 95% intervals computed across the independent seed pairs. `win_rate` gives half credit for a tie. Timing covers feature encoding and scoring of decisions with multiple legal choices. Use fresh seeds for a final test after selecting a model.

Add `--lookahead` to `evaluate` to give the `--model` team the original endgame search. `--search SETTINGS` sets the model team's search, and `--opponent-search SETTINGS` gives the opposing team one as well, so two searches can play each other directly. `--search table` uses the table's settings. Otherwise list the settings, for example `cards=40,short=14,samples=16,candidates=4,z=2`:

| Setting | Meaning | Default |
|---|---|---|
| `cards` | Search once at most this many cards remain in all hands | 20 |
| `short` | ...and some hand holds at most this many cards | 3 |
| `samples` | Allocations of the hidden cards | 8 |
| `candidates` | Network plays to compare, besides going out and passing | 3 |
| `z` | Standard errors another play must beat the network's play by; 0 takes the best mean | 0 |
| `calls` | Allocations for searching a Peymān call before the first card; 0 leaves calls to the network | 0 |
| `belief` | 1 weights allocations by how well they explain the other seats' plays this round | 0 |
| `pool` | With belief, draw this many times `samples` and keep `samples` by weight; 1 plays all drawn allocations with their weights | 4 |
| `temp`, `floor` | With belief, the network's temperature in units of 100 points, and each option's minimum share of a uniform choice | 0.5, 0.05 |
| `threads` | Workers for one decision's rollouts | 1 |

The defaults are the original endgame search. `table` uses one thread per decision, because `evaluate` already plays deals in parallel; add `threads=12` with `--threads 1` to time decisions as the table makes them. Set `--opponent` to the same checkpoint to measure what a search adds. With `--timing`, the output also counts searched turns, their effective number of allocations, and searched calls with how many the search changed.

### What wider search gained

With the width-512 champion on both teams, each setting played the original endgame search on the same duplicate deals. The table below gives the result in points per round and the mean time per searched decision on one thread.

| Setting | Deals | Points per round | ms |
|---|---|---|---|
| Endgame, 16 allocations, 5 plays | 2,048 | +2.7 ± 1.9 | 11 |
| From 28 cards with a hand of 5 | 2,048 | +0.1 ± 3.0 | 20 |
| From 40 cards | 2,048 | −18.6 ± 4.3 | 65 |
| Every turn | 2,048 | −40.4 ± 4.9 | 200 |
| Every turn, z=2 | 1,024 | +6.1 ± 5.1 | 182 |
| From 40 cards, 16 allocations, 4 plays, z=2 | 1,024 | +10.4 ± 4.1 | 162 |
| Every turn, 16 allocations, 4 plays, z=2 (`table`) | 1,024 | +12.5 ± 5.2 | 346 |

Without the z threshold, wider search lost heavily. Early in a round, a handful of random allocations is too noisy, and taking the best of several noisy means rewards plays that were merely lucky. The allocations also treat every consistent hand as equally likely, while the network has learned what earlier plays reveal. Requiring two standard errors keeps the network's play unless the search is convincing. With that rule, searching every turn gained about as much as six hours of continuous training.

Later comparisons played two searches against each other directly, again with the width-512 champion on both teams and 1,024 duplicate deals each. Decision times are on all 12 threads of an i7-9750H.

| Comparison | Points per round | ms per decision |
|---|---|---|
| 32 allocations against 16 | +9.8 ± 5.2 | 58 against 32 |
| 64 allocations against 32 | +6.2 ± 5.0 | |
| Call search on 64 allocations against none, both with 32 | +4.2 ± 3.4 | |
| Belief, 32 drawn and 16 kept by weight, against 16 | −3.1 ± 5.4 | |
| Belief weights on 32 allocations against the same 32 unweighted | −3.2 ± 5.0 | |

More allocations keep paying off, so the table now plays out 64 and searches calls on 64 more. Against plain network play, that search wins 59.5% ± 1.5% of rounds and 48.0 ± 6.0 points per round, about 177 game Elo. A move then takes 141 ms on average and 378 ms at the 95th percentile. The call search changed 331 of 5,773 network decisions.

Weighting allocations by plausibility did not help, although the weights are informative. In the middle of a round, the real hands look more plausible than 91% of random allocations at the default temperature, and than 99% at `temp=0.1`. The trouble is the proposal: plausible allocations are a tiny part of all consistent ones, so a few dozen uniform draws rarely come near them, and the weights mostly shrink the effective number of allocations to about 12 of 32. Using the inference would need allocations that follow the round, for example a particle filter updated after every play.

To reproduce the full-match table with the Windows release build, run both opponents on the recorded seed range. Using the same C++ standard library matters because its shuffle implementation determines the deals.

```powershell
foreach ($opponent in 'classic','guide') {
    .\out\build\release\ToranjAI.exe evaluate --model models/move-v1.bin --opponent $opponent --deals 1024 --seed 3600100000 --limit 500 --threads 2
}
```
