# FOURM Resource Development Guide

Place each resource inside `resources/<resource_name>/` with an `fxmanifest.lua`:

```lua
fx_version 'fourm-v1'
game 'gta4'
author 'YourName'
description 'My custom mode'

dependency 'chat'
shared_script 'shared.lua'
server_script 'server.lua'
client_script 'client.lua'
```

Load it in `server.cfg` with `ensure <resource_name>`, or live from the server console using `ensure <resource_name>` / `restart <resource_name>`.
