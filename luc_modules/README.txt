================================================================
 LUC AI MODULES  (lanternl ported to LUC)
================================================================

Lanternl (mini-PyTorch, first written in Lua) ported to LUC as third-party modules - logic unchanged.

REQUIRES: luc.exe / luc build from src/ in the same zip (needs metatable + import + os.difftime). Older luc errors on setmetatable / import.

--- USAGE ---

Option 1 (easiest): put luc_modules/ next to your .luc file, then:

    import ai

    local model = ai.LMTrain {
        data = "hello world, this is luc ai!",
        preset = "auto",
        epochs = 300
    }
    model:run()
    print(model:generate("hello", 20))

Option 2: luc_modules elsewhere needs the env var:
    Windows:  set LUC_PATH=C:\path\to\luc_modules
    Linux:    export LUC_PATH=/path/to/luc_modules

require("ai") still works - import and require search the same place.

--- NATIVE CPU KERNELS ---

luc builds that include `aikern` (require("aikern"), built into luc.exe) run the
matrix products (matrix.multiply / matmul_nt / matmul_tn) in C. Results are
bit-for-bit the same as the LUC loops, about 7x faster training overall.
`print(ai.Matrix.native)` shows whether they are active; older luc builds simply
fall back to the LUC loops.

--- LUC LISTS ---

Tensor.from, matrix.from, Embedding, cross_entropy, loss targets, Transformer
ids and LMTrain:generate accept LUC lists too: F.Tensor.from([[0, 1], [1, 0]]).

--- NO GPU (CPU only) ---

These all run fine:
  ai.LMTrain        - fast LM training (CPU preset)
  ai.Tokenizer      - BPE tokenizer
  ai.forge          - autograd engine
  ai.Matrix/Tensor  - LUC matrix backend
  nn.*, optim.*, rope.*, positional.*, data.*

Without luc_modules/lucTL.so the GPU modules (GPUTransformer, LucTL) switch themselves off
and the ai module stays on the CPU. No crash, nothing to do.

--- GPU (lucTL, CUDA) ---

lucTL is the CUDA backend (cuda/lucTL_core.cu + cuda/lucTL_train.cu). LUC talks to it
through lucffi, a small FFI built into luc (require("lucffi")). Linux x64 + NVIDIA GPU.

Kaggle / Colab (GPU on, from the repo root):
    bash cuda/build_kaggle.sh          builds ./luc and luc_modules/lucTL.so, runs the check

Then train on the GPU:
    import ai
    create model = ai.LMTrain({ "data": text, "backend": "gpu", "graph": true })
    model:run()

ai.LucTL.available tells you if the backend loaded; ai.Matrix.backends() lists
luctl_adapter / gpu (cuBLAS) / blas (OpenBLAS). See cuda/README.txt for details.

Renamed from the Lua version: luaTL -> lucTL (luaTL.luc -> lucTL.luc,
luaTL_train.luc -> lucTL_train.luc, luatl_adapter.luc -> luctl_adapter.luc,
luaTL.so -> lucTL.so, C functions luaTL_* -> lucTL_*, ai.LuaTL -> ai.LucTL).

--- REINFORCEMENT LEARNING (ai.rl) ---

Teach an AI to play YOUR game. You describe the game, ai.rl does the learning (DQN):
    import ai
    create game = ai.rl.env({
        "actions": ["left", "straight", "right"],      -- or a number: 3 -> 0, 1, 2
        "reset":   function() ... end,                 -- start a new round
        "observe": function() return [ ... ] end,      -- what the AI sees (numbers, about -1..1)
        "step":    function(action) ... return reward, done end,
        "draw":    function(info) ... end,             -- optional, draw a frame (window)
        "running": function() return window.running() end   -- optional
    })
    create agent = ai.rl.agent(game)        -- or ai.rl.agent(game, { "hidden": [32, 32] })
    agent:train({ "episodes": 300 })        -- show_every = 10, stop_at = average to stop at
    agent:save("my.rl")                     -- ai.rl.load("my.rl", game)
    agent:play()                            -- watch it; agent:act(obs) -> action name

Helpers: ai.rl.rays(x, y, angle, hit, { count, spread, range }) = distance sensors
(0 = wall right here, 1 = clear); ai.rl.norm(v, lo, hi) maps a value to -1..1.
Tips: reward a little for every bit of progress, not only at the finish; end the round
(done = true) on a crash. Demo: demos/ai_libaries/ai_race.luc

--- SEVERAL GPUs (multi-GPU, one machine) ---

Add "gpus" to a GPU LMTrain; nothing else changes:
    import ai
    create model = ai.LMTrain({ "data": text, "backend": "gpu", "gpus": 2 })
    model:run()
    print(model:generate("hello", 20))

"gpus": 2 uses GPUs 0 and 1; "gpus": [0, 2] picks them by number. model:run() starts the
same script once more per extra GPU (CUDA_VISIBLE_DEVICES set for it). Each GPU trains on
its own share of the windows; every "sync_every" steps (default 4, and at the end of each
epoch) the weights of all GPUs are averaged. Validation, early stopping and auto_save run
on the first GPU; the extra processes exit after training and the script carries on in
the first one. Batch size is per GPU, so 2 GPUs see twice the tokens per step.

    "sync_every": 1      average after every step (closest to one big batch, slowest)
    "ddp_dir": "/tmp/x"  folder for the exchange files (default: new folder in /dev/shm)
    "ddp_timeout": 300   seconds to wait for another GPU before stopping

The GPUs talk through files, so they must be in the same machine (Kaggle 2x T4 works).
Linux only, like the GPU backend. Output of the extra GPUs: <ddp_dir>/rank<N>.log.
LUC_GPU=1 makes a single-GPU run use GPU 1. Needs a luc build with os.args().

--- FILE MAP (vs original lanternl repo) ---

  ai.lua                -> ai.luc
  ai/core/*.lua         -> *.luc  (flat filenames)
  ai/nn/*.lua           -> *.luc
  ai/data/*.lua         -> *.luc
  ai/optim/*.lua        -> *.luc
  ai/gpu/*.lua          -> lucTL*.luc / luctl_adapter.luc (ffi -> lucffi)
  ai/benchmarks/*.lua   -> *.luc

All flat (no subfolders) since LUC require uses simple module names: import transformer, import optim...
