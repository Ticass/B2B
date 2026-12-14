# Reaching IDA when the MCP server doesn't respond

The `mcp__plugin_ida-pro-mcp_idalib__*` tools are one way to reach IDA. When they fail, the same
server can be run by hand and called over plain HTTP JSON-RPC. Every step below was tested on this
machine (IDA Professional 9.4, plugin `ida-pro-mcp` 0.1.0) by opening `BlackOps.exe.i64`,
decompiling `sub_71E200`, running `int_convert` and closing the database.

## What is installed

There are two separate IDA MCP servers. They fail in different ways.

| Name in Claude | What it is | Where it is configured |
| --- | --- | --- |
| `plugin:ida-pro-mcp:idalib` (tools `mcp__plugin_ida-pro-mcp_idalib__*`) | **Headless.** `idalib-mcp --stdio`, started by Claude Code. It needs no IDA window. **Use this one.** | `%USERPROFILE%\.claude\plugins\cache\mrexodia\ida-pro-mcp\0.1.0\.claude-plugin\plugin.json` |
| `ida-pro-mcp` (HTTP) | **GUI plugin.** A server inside a running IDA window, at `http://127.0.0.1:13337/mcp`. | `mcpServers` in `%USERPROFILE%\.claude.json`; plugin files in `%APPDATA%\Hex-Rays\IDA Pro\plugins\ida_mcp*` |

**The startup warning `ida-pro-mcp (CLIENT_HTTP_UNEXPECTED_CONTENT): "Unexpected content type: null"`
only concerns the GUI entry.** It appears whenever no IDA window has its MCP server started, and
the headless tools still work. To use the GUI one:

1. Open the database in IDA.
2. Start the server with **Edit → Plugins → MCP** (Ctrl+Alt+M).

### Pieces of the headless server

- **Supervisor:** `idalib-mcp`. It keeps one **worker** process per open database.
- **Workers:** each is a detached process that serves its database on a random localhost port.
  - A worker outlives the supervisor that started it, and exits after an idle timeout.
  - Every worker registers itself in a file:
    `%APPDATA%\Hex-Rays\IDA Pro\mcp\instances\instance_<port>.json`
    (fields `host`, `port`, `pid`, `idb_path`, `backend`).
  - A new supervisor that opens the same path adopts the running worker.
- **Databases** (open the `.i64` so earlier analysis and names are kept):

| Binary | IDB |
| --- | --- |
| BO1 (T5) | `C:\Program Files (x86)\Steam\steamapps\common\Call of Duty Black Ops\BlackOps.exe.i64` |
| BO2 ZM (T6) | `C:\Program Files (x86)\Steam\steamapps\common\Call of Duty Black Ops II\t6zm.exe.i64` |
| BO2 Linker | `C:\Program Files (x86)\Steam\steamapps\common\Call of Duty Black Ops II\bin\Linker.exe.i64` |
| BO2 Radiant | `C:\Program Files (x86)\Steam\steamapps\common\Call of Duty Black Ops II\bin\CoD9Radiant.exe.i64` |
| WaW | `C:\Program Files (x86)\Steam\steamapps\common\Call of Duty World at War\CoDWaW.exe.i64` |

## Step 1: retry through Claude first

Calling any `mcp__plugin_ida-pro-mcp_idalib__*` tool, or a ToolSearch query naming the server, makes
Claude Code reconnect, with a wait between tries. Try `server_health` or `idb_list` once or twice.
If the tools are only listed as deferred, load them with ToolSearch
(`select:mcp__plugin_ida-pro-mcp_idalib__idb_open,...`).

Common causes, and what to do:

| Symptom | Cause | Fix |
| --- | --- | --- |
| `idb_open` hangs or fails with a lock error | Another worker (an older session, or one orphaned by a crash) holds the database | Reach that worker directly (Step 3), or close it with `idb_close`. Kill its process only if it is yours. |
| `idb_open` returns quickly but tool calls time out | The worker is still running auto-analysis on a fresh binary | Open the `.i64`, not the `.exe`, and wait. Check `server_health` for `auto_analysis_ready`. |
| Error: too many workers | The supervisor's limit of 4 (`--max-workers`) is reached | `idb_close` databases you are done with. |
| A tool says "database required" | Every tool call needs `database=<session id>` | Use the id from `idb_open` or `idb_list`. A file name is not accepted. |

## Step 2: run the server by hand over HTTP

Start a supervisor on a fixed port, in its own terminal or as a background task:

```powershell
uv run --project "$env:USERPROFILE\.claude\plugins\cache\mrexodia\ida-pro-mcp\0.1.0" idalib-mcp --host 127.0.0.1 --port 8745
```

It prints `Streamable HTTP: http://127.0.0.1:8745/mcp` when ready (in about 5 s). The endpoint takes
plain JSON-RPC POSTs and needs no `initialize` handshake. This helper works in Windows PowerShell 5.1
and pwsh 7:

```powershell
function Invoke-Ida
{
    param(
        [Parameter(Mandatory)][string]$Tool,
        [hashtable]$Arguments = @{},
        [int]$Port = 8745,
        [int]$TimeoutSec = 600
    )
    $body = @{ jsonrpc = '2.0'; id = 1; method = 'tools/call'; params = @{ name = $Tool; arguments = $Arguments } } |
        ConvertTo-Json -Depth 20 -Compress
    $response = Invoke-WebRequest -Uri "http://127.0.0.1:$Port/mcp" -Method Post -Body $body `
        -ContentType 'application/json' -Headers @{ Accept = 'application/json, text/event-stream' } `
        -UseBasicParsing -TimeoutSec $TimeoutSec
    ($response.Content | ConvertFrom-Json).result.structuredContent
}
```

A typical session:

```powershell
Invoke-Ida idb_open @{ input_path = 'C:\Program Files (x86)\Steam\steamapps\common\Call of Duty Black Ops\BlackOps.exe.i64'; preferred_session_id = 'bo1' }
Invoke-Ida decompile @{ addr = '0x71E200'; database = 'bo1' }
Invoke-Ida xrefs_to @{ addrs = '0x71E200'; database = 'bo1' }
Invoke-Ida int_convert @{ inputs = @(@{ text = '0x71E200' }); database = 'bo1' }
Invoke-Ida idb_close @{ database = 'bo1'; save = $false }
```

- **Tool names and arguments** are exactly those of the MCP tools. `method = 'tools/list'` returns
  every tool with its input schema.
- **Errors** come back in the result: `isError` is true and the message is in `content[0].text`.
  Read them instead of assuming the call worked.
- **CLAUDE.md still applies.** Number bases go through `int_convert`, and every conclusion names
  the function or instruction it came from.
- **When done:**
  - `idb_close` the database, with `save = $true` only if you renamed or typed things worth keeping.
  - Stop the supervisor you started.

## Step 3: call a worker directly

A worker answers the same JSON-RPC on its own port, so a database that is already open can be used
even when no supervisor will take it. This is the fix for a lock held by an orphaned worker. It is
how the session-16 investigation of `t6zm.exe` was done (see `AGENT_HANDOFF.md`).

```powershell
Get-ChildItem "$env:APPDATA\Hex-Rays\IDA Pro\mcp\instances" | ForEach-Object { Get-Content $_.FullName -Raw | ConvertFrom-Json } |
    Select-Object port, pid, idb_path, backend
Invoke-Ida server_health -Port <worker port>
Invoke-Ida decompile @{ addr = '0x7FBD30' } -Port <worker port>
```

- **Leave out `database` on a worker:** it serves only the database it holds.
- **Check `idb_path` in the `server_health` answer**, so you know which binary you are reading.
- **Stale entries:** a registry file can outlive its worker, so a dead `pid` means a stale entry. A
  stale file can be deleted. A live worker's process belongs to whoever opened it: stop only your
  own.

## Step 4: without MCP

If idalib itself won't start (`import idapro` fails in the server log), re-activate it:

```powershell
uv run "C:\Program Files\IDA Professional 9.4\idalib\python\py-activate-idalib.py"
```

Then restart Claude Code so the plugin's server restarts. As a last resort:

1. Open the `.i64` in the IDA window and start the GUI server (Edit → Plugins → MCP).
2. The `ida-pro-mcp` HTTP tools then connect at port 13337.
3. The same `Invoke-Ida` calls also work against it with `-Port 13337`.
