# AI assistant (MCP) support

Experimental, on the `mcp-support` branch. Off by default.

Settings > Audio & Projects > "Let an AI assistant use this project (MCP server)" starts a small server on
`http://127.0.0.1:7117/mcp` (this computer only; the port can be set with the `mcpPort` setting).

Connect Claude Code: `claude mcp add --transport http ravenyr http://127.0.0.1:7117/mcp`
(Claude Desktop: use an MCP bridge such as `npx mcp-remote http://127.0.0.1:7117/mcp`.)

## Tools

| Tool | What it does |
|---|---|
| `get_project`, `list_tracks`, `list_clips` | Look at the project |
| `import_audio` | Bring audio files in, one new track each |
| `set_mix` | Faders (-60..+6 dB), pan, mute, solo |
| `set_send` | Send level to an FX / bus track |
| `analyze_tracks` | Peak, RMS, LUFS, crest, stereo correlation, six-band tonal balance per track and for the sum |
| `timing_report` | Finds drum hits, reports how far each is from the grid (ms) |
| `quantize_audio` | Lines a multitrack kit up to the grid (preview by default, `apply: true` to do it) |
| `undo`, `redo` | Take changes back |

Every change is one undo step. `analyze_tracks` measures the clips with fader, pan, mute and solo applied; it does not
include plugins, amp rigs or instrument / MIDI tracks.

## Safety

* Listens on 127.0.0.1 only and rejects requests with a foreign `Host` or `Origin` header (web pages cannot drive it).
* `import_audio` only takes existing audio files by absolute path.
