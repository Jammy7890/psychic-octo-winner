# AI Decorator (Geode mod for Geometry Dash)

Open the editor, press pause, press **AI Decorate**, describe a theme ("neon cyberpunk city at night, rain"),
press **Decorate**. The mod asks an AI for a decoration script and expands it locally into hundreds or thousands of
decoration objects plus color triggers: gradient skies, silhouettes, clouds/clumps of the game's own decorations,
particles, accent waves, ground trim, and color shifts along the level.

Targets **Geode v6.0.0 / GD 2.2091** (current stable when this was written).

## Buttons

| Button | What it does | Costs an AI request? |
|---|---|---|
| **Decorate** | Asks the AI for a new plan and applies it (replaces the previous batch from this session) | yes (1) |
| **Re-roll** | Same plan, new random layout | no |
| **More** | Same plan, about 1.6x denser each press (up to your object cap) | no |
| **Undo** | Removes the last batch | no |
| **Reply** | Shows the AI's raw reply plus which model answered and how many tokens it used | no |

## Setup (Gemini, free tier)

1. Open <https://aistudio.google.com/apikey>, sign in with a Google account, click **Create API key**, copy it. Don't enable billing; the free tier needs none.
2. In Geometry Dash: Geode button on the main menu > **AI Decorator** > settings > paste the key into **API Key**. Everything else is pre-filled.
3. Editor > pause > **AI Decorate**.

Defaults you can change:

- **Model**: `gemini-3.8-flash, gemini-3.6-flash, gemini-3.5-flash-lite`. A comma-separated list, best first. If a model is rate-limited, retired, or gives an unusable reply, the next one is tried automatically, so you get the smartest model that's available. The bigger Flash models have small free daily limits (reported around 20/day), which is plenty because **Re-roll and More are free**. The Flash-Lite model is the high-volume fallback. Check your real limits on the Rate limits page in AI Studio; they are per project and change without notice.
- **Reasoning effort**: `low` (fast). Try `medium` or `high` for fancier plans. If a provider rejects the field, the mod retries without it.
- **Max reply tokens**: 4000. Thinking models spend tokens before answering, so leave headroom.
- **Max decoration objects**: 5000 (up to 30000). The mod aims for about 16 objects per block of level length and scales the AI's plan to fit.
- **Reuse saved plans**: on. Pressing Decorate with identical text on the same level reuses the plan instead of calling the AI.
- **Daily request cap**: 50.

Any OpenAI-compatible provider works (set API URL, key, model). Examples (check current free-tier terms): OpenRouter
`https://openrouter.ai/api/v1`, Groq `https://api.groq.com/openai/v1`, local Ollama `http://localhost:11434/v1`
(key empty; free but slow on most PCs).

## If it isn't working

Look at the small line at the bottom of the popup. It shows the **server | model | key status | themes found**, e.g.
`generativelanguage.googleapis.com | gemini-3.8-flash | key set | 31 themes`.

- Server shows `localhost` or `NO KEY`? Your saved settings are from an earlier version (Geode keeps values you've saved, even if
  the defaults change). Open the mod settings and set **API URL** to `https://generativelanguage.googleapis.com/v1beta/openai`,
  paste your key, and set **Model** to `gemini-3.8-flash, gemini-3.6-flash, gemini-3.5-flash-lite`.
- After Decorate, the status says which model answered and how many tokens it used (`gemini-3.8-flash answered (812 tokens, finish=stop)`).
  If it says `(saved plan, no AI request)`, it reused a cached plan; change the text to ask the AI again, or turn off **Reuse saved plans**.
- Press **Reply** to see exactly what the AI sent. Plans with no real decoration commands are rejected, never applied and never saved,
  and the next model in your list is tried.
- If an answer is cut off (`finish=length`), the mod retries automatically with double the token budget (up to 16000).
  It always uses at least 3000 tokens regardless of what an old saved setting says.

## Getting better results

- **Be specific**: "synthwave sunset over a desert, big sun, cacti silhouettes, drifting stars" beats "cool".
- If it looks thin, press **More**. If it looks wrong, press **Re-roll**. Neither costs a request.
- The mod tells the AI your level's length, height profile and a target object count, and automatically scales up
  timid plans so the level never ends up nearly empty.
- The AI can use the game's own decoration library. The mod discovers it at runtime from the sprite names (clouds, gears,
  chains, bushes, and so on) and shows how many themes it found at the bottom of the popup. If it shows 0, only
  blocks/slabs/spikes are used, but everything else still works.
- Colors appear when color triggers run, so **playtest** to see the real palette; in the editor the new color channels
  look white until then. Any palette slot the AI forgot to define gets a default color automatically.

## Building the `.geode` file

A `.geode` is compiled native code, so it has to be built with the Geode SDK:

1. Create a GitHub repo and upload this whole folder (including the hidden `.github` folder).
2. **Actions** tab > **Build .geode** > **Run workflow**.
3. Download the **Build Output** artifact. It contains `<your-github-name>.ai-decorator.geode` for Windows, macOS, Android and iOS.
4. Drop the `.geode` into `<Geometry Dash>/geode/mods/` (or open it with the Geode installer UI) and restart.

Nothing in `mod.json` needs editing: the workflow sets the mod `id` and `developer` from your GitHub username
(`.github/scripts/autofill-mod-json.js`). A local build also works (`geode build`; the id will be `local.ai-decorator`).

On an older game (2.2081 / Geode v5)? Set `"geode": "5.x.x"` and `"gd"` to `2.2081` in `mod.json`, and add `sdk: v5.x`
under `with:` in the workflow.

## The script language (what the AI writes)

```
col <slot> <hex> [x] [dur]          color from x onward (slot: bg gnd line 0-9)
grad <hexTop> <hexBottom> <x0> <x1> <y0> <y1> <steps>     smooth vertical gradient
rect <x0> <x1> <y0> <y1> <slot>     one big stretched block
hills <x0> <x1> <base> <amp> <period> <width> <slot>      silhouette from the ground up
skyline <x0> <x1> <ymin> <ymax> <wmin> <wmax> <slot>      building silhouettes
scatter <obj> <n> <x0> <x1> <y0> <y1> <slot> <smin> <smax> [rot|rand]
cluster <obj> <groups> <per> <x0> <x1> <y0> <y1> <spread> <slot> <smin> <smax> [rot|rand]
fill <obj> <x0> <x1> <y0> <y1> <slot> <density> <scale>
line <obj> <x0> <y0> <x1> <y1> <step> <slot> <scale>
wave <obj> <x0> <x1> <y> <amp> <period> <step> <slot> <scale>
```

`<obj>` is a shape (`blk slab spk sml`), a discovered theme, or a name from the **Extra objects** setting (`name=id`).
Slots 0-9 are color channels 990-999; gradients use channels 900-989.

## Safety

- Every generated object is **No Touch + Passable** and sits on the back layers (B5/B4), so decoration can't change gameplay.
- Output is hard-capped by **Max decoration objects**. Structural pieces (gradients, silhouettes) are never thinned; free-form scatter is.
- **Undo** removes the last batch. Your own objects are never modified or removed.

## Limits

- Not run in-game by the author; the planning/generation code is unit-tested, the Geode glue is not. If the CI build fails, send the log.
- Decoration quality depends on the model. The first-run object style (blocks, slabs, spikes, game decor themes) is stylized, not hand-drawn.
- API keys are stored in plain text in the mod's save data.

## Tests

`sh tests/run.sh` (needs only g++) runs unit tests, a corpus of realistic good/sloppy/truncated/hostile AI replies, a
random-garbage fuzz, a grammar fuzz with extreme numbers, and a 28,000-object scale test, all under AddressSanitizer/UBSan.

`DecoEngine.hpp` and `Util.hpp` are plain C++ with no Geode dependency, so parsing, budgeting, caps, JSON handling,
and model fallback parsing can be tested with any compiler.
