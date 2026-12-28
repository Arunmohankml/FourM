# FourM repair ledger

## Initial findings (before edits)

* CRITICAL. VKRP server log records several access violations including Lua equalkey (ltable.c:216). Windows Application errors also identify FourMServer.exe. Last session ends after phone activation. No evidence ties all faults to the button. Server scheduler keeps a vector reference across lua_resume even though CreateThread/SetTimeout can grow it. JSON event dispatch pushes arbitrary arguments without checking Lua stack space.
* CRITICAL. VKRP login HTML posts to a WebView iframe. The injected script picks the frame webview but C++ subscribes on the top document. No UserAction callback in the captured game log. Client Lua treats missing updPassword as registration, compares locally and allows savePassword to replace stored data. No authentication API or DB transaction. rp/reg.lua handles login and calls Wait inside non-yieldable pcall.
* HIGH. Game log at 32–34s records repeated caught access violations for IsPlayerDead, IsPlayerControlOn, GetVehiclePlayerWouldEnter and IsPlayerTargettingAnything. Network status continues to 79s. GetPlayerId returns the server ID while the adapter uses GTA slot zero. Game-thread Lua and chat mutate ReliablePeer concurrently with network ACKs. Reconnect retains old peer state. Duplicate handshake replays activation.
* HIGH. Release assertions compile away server startup, socket setup and validation in the integration test. Console thread can stop Lua during Tick. Reliable ACKs skip gaps and exhausted retries remain queued.
* MEDIUM. Lua inventory and baseevents log type errors. Server serializes numeric table keys as strings. Resource stop retains threads. Launcher and server have unchecked numeric conversions.
* LOW. Architecture describes v1 and bitmask ACKs, actual protocol is v2 with one cumulative ACK. Tests have absolute machine paths.

## Comparison with local sources

Four-MP NetworkManager.cpp pairs connect/disconnect hooks. IV-Network CLocalPlayer.cpp throttles pure sync separately from reliable events. IVMultiplayer CLocalPlayer.cpp handles spawn separately. MultiIV RemotePlayer.cs separates target and smoothed transforms. gta-iv-multiplayer ServerPlayer.cs sends explicit position commands. LibertyMultiplayer server-rust/src/main.rs uses a receive queue and separate position state. ECRP CPlayerManager.nut explicitly checks player ID existence. These are targeted comparisons only. No source copied.

## Repair and verification record

The login route is VKRP-specific. The freeroam server and the launcher's separate server password are independent of the in-game account. The previous implementation sent saved passwords to the game and trusted the client to register users. Login now flows from login/html/index.html through the top WebView bridge, the resource-scoped callback queue, login/client.lua, ft_login:submit over UDP, account.cpp and ft_login:result. The server checks admission before writing account data, activates once after verification and suppresses pre-login gameplay. The verified client fires the local login event in rp/reg.lua. Account records persist across restarts. Sessions end on disconnect.

### What the tests establish

* Release builds for x64 and Win32 completed. Build output is in builds/rescue-build.log. Release server symbols are retained for crash investigation. Lua coroutine errors now include tracebacks.
* The original server accepted the new test handshake but provided no login decision. This demonstrates the missing server contract. It does not reproduce a fatal click. The original native wrapper also reported a nonexistent texture as loaded after two requests with no GTA runtime. The x86 regression failed before removing that behavior and passed afterward. Native texture checks now use the guarded call path. If the spawn dictionary is unavailable after five seconds, the player stays at the current location and receives a notification.
* CTest passed three consecutive runs with assertions enabled. Exercises actual UDP clients, serialization, snapshots, chat, 128 nested Lua timers, array round trips, occupied driver seat rejection, stale state, driver departure, transfer and vehicle deletion. The occupied driver test failed on the earlier implementation.
* Node runs the actual HTML submit handler and injected JavaScript in a test DOM. The x86 FourMClientLuaTest runs the client callback queue, native wrappers and Lua scheduler. Node carries the test events over loopback UDP to the real server, streams the login script from its HTTP endpoint and delivers its decision back to Lua. There is no substitute success response. The lost request case withholds a submission and advances the client scheduler.
* VKRP mode copies Lua/HTML/JSON into a disposable working directory. It exercises the configured server resources and eight selected client scripts, including registration, returning login and the missing-texture fallback. Tested empty input, wrong password, new registration, legacy account, duplicate submissions, retry, whitelist rejection, logout and restart. The harness checks for client coroutine and callback errors, server errors and leaked fixture passwords in logs. It does not load private account files.
* The packaged smoke test checks launcher UI discovery and GTA IV 1.0.7.0 detection, malformed config rejection, fragmented HTTP discovery, a separate running server and two CLI clients covering join, movement, chat, disconnect and shutdown. HTTP partial reads originally reproduced a connection reset.
* The package script now stages a fresh directory under builds. Its previous first step recursively deleted dist, including VKRP and persistent data. The standalone VKRP server and symbols were updated in place while inactive. The previous server binary is builds/baseline-server.exe. It requires its original resource versions. The packaged launcher and client are separate from the running installation.

### Reproduction from the repository root

Run scripts/build.ps1, then CTest with --test-dir builds/x64 -C Release --output-on-failure. Run node tests/login.mjs normally, with FOURM_VKRP=1, and with FOURM_VKRP=1 plus FOURM_LEGACY=1. Run scripts/package.ps1 and pass its output directory to node tests/packaged.mjs. Use disposable credentials and trusted local networks only.

### Open issues by priority

* CRITICAL. No matching fatal game dump or native stack tied to a button click. The logged first-chance faults continued into later network ticks. A live WebView2/GTA run with the rebuilt client and a captured stack is still needed. The historical server equalkey crash was not reproduced by the isolated tests.
* HIGH. Credentials travel over unencrypted UDP and legacy files remain plaintext. New registrations use salted PBKDF2 via Windows CNG. Only one verification runs at a time and other callers can receive a retry response. No production security certification. Server Lua resources, account names, authorization, remote content and launcher APIs need a separate trust-boundary review.
* HIGH. Legacy peers retain the original acknowledgment behavior. Ordered peers now acknowledge the contiguous prefix. No real two-game-client verification. Handling of damage, animations, seat discovery beyond the first passenger, reconnect under load, streaming and physical entity cleanup still need game tests.
* MEDIUM. Headless tests supply DOM and WebView endpoints and omit graphics, injection, physical game natives, real menu input and most downloaded client scripts. Some CitizenIV APIs remain incomplete, including removal of event handlers, metadata, exports and remote player enumeration. No claim of broad compatibility or exhaustive dependency audit.
* LOW. Retain matching server symbols when diagnosing faults. The workspace has no Git metadata. Preserve separate backups of the VKRP distribution and data.
