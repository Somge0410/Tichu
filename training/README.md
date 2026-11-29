# Train the Chahar Toranj AI

Each generation trains one network to score ordinary plays, passes, bomb interrupts, Grand Peymān, Peymān, exchanges and Ārezu (Mahjong) wishes. A winning joint checkpoint controls these decisions in the arena, the console and the Windows table. Azhdahā (Dragon) gifts follow a fixed rule: the trick goes to the opponent holding more cards, the one likelier to finish last and hand their tricks to the first finisher. In 16,384 paired rounds between copies of the 256-unit champion, this rule gained 2.0 ± 0.2 points per round over always choosing the next opponent.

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

Elo is a local estimate of team performance against the hand planner, fixed at 1500. Every champion and the Classic bot play the same 4,096 independent deals as both teams, starting at seed 4050000000. Wins count one and ties count half. With half a win and half a loss added for finite estimates, the rating is `1500 + 400 × log10((score + 0.5) / (games − score + 0.5))`. The roster includes the paired 95% interval for each rating. Width champions earn their places through head-to-head play. The Elo estimates make different widths comparable against a common opponent.

Open **Bots** in the table lobby to see the options. **Best rated** selects the highest displayed Elo among trained widths, preferring the smaller width on a tie. The menu and the start of each match read the latest roster. A match keeps the weights it started with. A custom checkpoint that matches a measured champion shows its rating. Other custom files show **Unrated**.

Publication runs automatically during training. To import earlier runs saved directly under `out`, or a run in another directory, use the following commands. Repeating an import reuses the recorded decisions.

```powershell
.\training\train.ps1 --sync-champions
.\training\train.ps1 --sync-champions --run D:/ToranjRuns/my-run
```

Repository builds read the live roster. To share a standalone table, build `ChaharToranj` and copy the executable, `move-model.bin` and its adjacent `champions` directory together. The build refreshes that portable snapshot. For isolated training experiments, `--champions PATH` directs publication to a separate directory.

## What each score uses

For each decision the engine supplies the legal moves and the acting seat's filtered `GameKnowlege`. The 381 state inputs encode known card locations, hand sizes, calls, current trick, wish, first finisher, and each seat's most recent play or pass. Relative seat 0 is always self and seat 2 is the partner.

The first 93 action inputs describe the play and the remaining hand, including the physical cards, combination type, assigned Phoenix rank, bombs, partner control and opponents close to going out. An exact subset calculation finds the fewest legal combinations needed to empty the hand on uncontested leads. Joint checkpoints add 40 inputs covering the decision, recipient, candidate rank and suit, known copies, hand strength and the cost of giving away a card.

Grand Peymān sees the first eight cards. Ordinary Peymān can be learned before the exchange and before the first play. Exchanges choose a card for each recipient in turn. Later choices see the cards already set aside, and all three gifts are committed before any received cards are revealed. A player holding Ārezu can choose any ordinary rank or skip the wish.

The network computes the state projection once per decision. For each candidate, it adds the action projection and applies ReLU to form the first hidden layer. Each additional hidden layer applies its learned matrix and bias followed by ReLU. The scalar score combines the last hidden layer's output with a direct linear connection from the candidate action. Differences between scores are trained in units of 100 team-margin points. The joint policy also takes an immediately available double victory and declines a declaration once another player has already finished first.

When upgrading a move-only policy, the trainer first tests the same move weights with starting preferences for exchanges, calls and wishes. This comparison uses at least 2,048 fresh deals in both team assignments. If it passes, `joint-start.bin` becomes the incumbent. Fitted updates then have to beat that starting strategy on fresh deals.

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

Add `--lookahead` to `evaluate` to give the `--model` team the Windows table's endgame search. Set `--opponent` to the same checkpoint to measure how much the search adds.

To reproduce the full-match table with the Windows release build, run both opponents on the recorded seed range. Using the same C++ standard library matters because its shuffle implementation determines the deals.

```powershell
foreach ($opponent in 'classic','guide') {
    .\out\build\release\ToranjAI.exe evaluate --model models/move-v1.bin --opponent $opponent --deals 1024 --seed 3600100000 --limit 500 --threads 2
}
```
