# Performance and F11 menu

The VKRP F11 helper calls the shared DrawWindow function in rp/util.lua. FourM now renders the replacement menu through its overlay. The Lua code retains the menuactive and menuresult interface. Select with the mouse or number keys, turn pages with the wheel or Page Up and Page Down, and close with Escape or the right mouse button. The menu no longer disables the game camera or player control.

The client reuses its rendering state block and uploads the HUD texture when its contents change. Lua native calls use fixed storage for output arguments. The client and server skip scanning sleeping Lua threads until the next wake time. Server Wait(0) resumes after at least 16 ms. Scripts requiring a faster cadence need a positive wait or a revised design.

The client writes LuaPerf entries for expensive coroutine resumes in fourm_client.log. The server writes the five most expensive qualifying entries to its log. Entries include the resource, source when available, call count, total time and worst resume time. Synchronous event handlers and native rendering time are not included in these totals.

## Verification

The x86 Lua test covers menu paging, selection, cancellation and cleanup. The patched util.lua also passes Lua parsing. CTest and the login integration tests passed. A synthetic server scheduler test recorded 5,000 resumes for 100 Wait(0) loops over one simulated second at a 5 ms server tick, compared with 20,000 resumes at the previous cadence.

The menu has not been visually verified inside GTA IV. Mouse capture, cursor visibility, frame rate and input behavior still need an in-game check. No claim is made that all VKRP scripts are free of bottlenecks. Collect the client and server LuaPerf logs during the slowdown to identify remaining expensive scripts.

## Installing the staged update

Close GTA IV, FourMLauncher and FourMServer. Run the apply.ps1 in the staged update directory using PowerShell. It backs up the files it replaces. Restart the VKRP server and reconnect with the updated launcher so the changed resource is downloaded. The running installation remains unchanged until the update is applied. The staging step also saves a copy of the original menu script under builds. Account databases and server configuration are left untouched.

The update targets the existing dist/FourM-Launcher and dist/FourM-VKRP-Server folders. Other installations need the matching client DLL, server executable and rp/util.lua copied into their corresponding locations.

