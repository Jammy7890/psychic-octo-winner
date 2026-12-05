# AI Decorator (Geode mod for Geometry Dash)

Open the editor, press pause, press **AI Decorate**, type a theme ("neon cyberpunk city at night, rain"),
press **Decorate**. The mod asks an AI for a short decoration plan and expands it into hundreds of
decoration objects plus color triggers.

Targets **Geode v6.0.0 / GD 2.2091** (current stable when this was written).

## Why it won't eat your credits

| Design choice | Effect |
|---|---|
| Default setup uses a **free-tier model** (Gemini Flash-Lite) | No billing needed. Keep billing off and nothing can charge you. |
| The AI writes a plan of ~5-15 short lines, **not objects** | ~300 output tokens per run. The mod expands the plan locally into up to thousands of objects. |
| **Re-roll (free)** | Same plan, new random layout, zero requests. |
| **Plan cache** (last 40) | Same prompt on the same level = reused plan, zero requests. |
| **Daily request cap** (default 50) | A free tier or prepaid balance can't be drained by accident. |
| `max_tokens` cap, tiny static system prompt | Hard ceiling on cost per request. |

## Setup (Gemini, free tier)

1. Open <https://aistudio.google.com/apikey> and sign in with a Google account.
2. Click **Create API key** and copy it. Don't enable billing; the free tier needs none.
3. In Geometry Dash: Geode button on the main menu > **AI Decorator** > settings, then set:
   - **API URL**: `https://generativelanguage.googleapis.com/v1beta/openai` (already the default)
   - **API Key**: paste your key
   - **Model**: `gemini-3.5-flash-lite` (already the default). If Google retires it, use another Flash-Lite model such as `gemini-3.1-flash-lite`.
4. Open a level in the editor > pause > **AI Decorate** > type a theme > **Decorate**.

Free-tier limits are per Google project and per model, change without notice, and reset at midnight Pacific.
Reports in late 2026 put Flash-Lite at roughly 10-15 requests/minute and ~500/day, with the bigger Flash models far lower
(~20/day). Your real numbers are on the Rate limits page in AI Studio. If you hit a limit, the mod says so; Re-roll still works.

**Empty replies?** Newer Gemini models "think" before answering and that uses up the token budget. Raise **Max reply tokens**
(try 3000) or set **Reasoning effort** to `low`.

### Other providers
Anything OpenAI-compatible works: set API URL, key and model. Examples (check their current free-tier terms):

- OpenRouter: `https://openrouter.ai/api/v1` (models ending in `:free`)
- Groq: `https://api.groq.com/openai/v1`
- Local Ollama (free, but slow on most PCs): `http://localhost:11434/v1`, key empty, model e.g. `qwen2.5:7b` after `ollama pull qwen2.5:7b`

## Building the `.geode` file

A `.geode` is compiled native code, so it has to be built with the Geode SDK. Easiest route, no installs:

1. Create a GitHub repo and upload this whole folder (including the hidden `.github` folder).
2. **Actions** tab > **Build .geode** > **Run workflow**.
3. Download the **Build Output** artifact. It contains `<your-github-name>.ai-decorator.geode` for Windows, macOS, Android and iOS.
4. Drop the `.geode` into `<Geometry Dash>/geode/mods/` (or open it with the Geode installer UI) and restart.

Nothing in `mod.json` needs editing: the workflow sets the mod `id` and `developer` from your GitHub username
automatically (`.github/scripts/autofill-mod-json.js`). A local build works too, using the built-in defaults.

Local build instead: install the [Geode CLI](https://docs.geode-sdk.org), then run `geode build` in this folder (the mod id will be `local.ai-decorator`).

On an older game (2.2081 / Geode v5)? Set `"geode": "5.x.x"` and `"gd"` to `2.2081` in `mod.json`, and add `sdk: v5.x` under `with:` in the workflow. The code only uses APIs shared by v5 and v6.

## How the plan works

The AI replies with lines like:

```
col bg 0b0620
col 0 ff4fd8
col 1 00e5ff
scatter blk 120 0 400 14 40 1 0.15 0.4 rand
wave slab 0 400 18 4 30 1 0 0.5
fill sml 0 400 0 2 0 0.25 0.6
```

Commands: `col`, `scatter`, `fill`, `line`, `wave`. Palette slots 0-9 map to color channels 990-999 and
`bg gnd line obj` map to the game's own channels. Objects: `blk slab spk sml`, plus anything you add in the
**Extra objects** setting (`name=id`).

## Safety

- Every generated object is **No Touch + Passable** and on layer **B4** (behind everything), so decoration can't change gameplay.
- Output is capped by **Max decoration objects**; oversized plans are thinned evenly.
- **Undo** removes the last batch. Your own objects are never modified or removed.

## Known limits (read these)

- Colors show up when triggers run, so **playtest** to see them; in the editor the new channels look white until then.
- Decoration is built from blocks, slabs and spikes (scaled, rotated, colored), plus any IDs you add. Think "stylized shapes", not hand-drawn art.
- Small local models sometimes produce sloppy plans. Bad lines are skipped and reported; Re-roll or a bigger model helps.
- API keys are stored in plain text in the mod's save data.

## Tests

`DecoEngine.hpp` and `Util.hpp` are plain C++ with no Geode dependency, so the plan parser, budget thinning,
hard cap, and JSON handling can be tested with any compiler.
