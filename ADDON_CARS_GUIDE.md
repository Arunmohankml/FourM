# FourM — How to Add Custom & Addon Cars to Your Server

This guide explains the exact folder layout, manifest format, handling/color/IDE files, and current `FourMClient.dll` streaming behavior for adding vehicles to any FourM GTA IV server (`FourM-Server` or `FourM-VKRP-Server`).

---

## 1. Resource Folder Layout

Create a folder inside your server's `resources/` directory named after your car (example: `resources/bmw/`):

```text
resources/
└── bmw/
    ├── fxmanifest.lua
    ├── vehicles.ide
    ├── handling.dat
    ├── carcols.dat
    ├── client.lua
    ├── server.lua
    └── stream/
        ├── bmw.wft
        └── bmw.wtd
```

> **Tip:** Both `.wft` (model) and `.wtd` (textures) must use the **exact same lowercase name** matching your desired spawn name (`bmw.wft` and `bmw.wtd`).

---

## 2. Manifest (`fxmanifest.lua`)

```lua
fx_version 'fourm-v1'
game 'gta4'
author 'Author Name'
description 'BMW i7 Addon Vehicle (spawn name: bmw)'

client_script 'client.lua'
server_script 'server.lua'

files {
    'vehicles.ide',
    'handling.dat',
    'carcols.dat',
    'stream/bmw.wft',
    'stream/bmw.wtd'
}

data_file 'VEHICLE_METADATA_FILE' 'vehicles.ide'
data_file 'HANDLING_FILE' 'handling.dat'
data_file 'CARCOLS_FILE' 'carcols.dat'
```

---

## 3. Vehicle Definition (`vehicles.ide`)

Defines the model name, handling link, in-game display name, animations, and wheel scale:

```text
cars
bmw,	bmw,	car,	BMW,	BMWI7,	VEH@STD,	NULL,	50,	999,	0.2899,	0.2899,	0,	5,	1.0,	0,	ext_all
end
```

- Column 1: Model name (`bmw` -> `stream/bmw.wft`)
- Column 2: Texture dictionary (`bmw` -> `stream/bmw.wtd`)
- Column 3: Vehicle type (`car`, `bike`, `boat`, `heli`, `plane`)
- Column 4: Handling ID (`BMW` -> must match line in `handling.dat`)
- Column 5: Game display name (`BMWI7`)
- Column 6: Animation group (`VEH@STD`, `VEH@LOW`, `VEH@VAN`, etc.)
- Columns 10–11: Front/rear wheel radius scale

---

## 4. Handling (`handling.dat`)

Take the handling line from the car mod's `Readme.txt` and **change the first column** to match Column 4 in `vehicles.ide`:

```text
; BMW i7 tuned handling (author: ReDZoONe-RPH)
BMW        2500.0 1.3   90    0.0   0.1  -0.30  0.3   6     0.25   1.0   260.0 0.30 0.65 0.8  40.0  1.30  0.99  13.5   0.19 0.4701 2.9  1.3  1.3  0.10 -0.17 0.0  0.5  1.7  1.2  0.8  1.5  0.0 25000 440010 0 0
```

---

## 5. Factory Colors (`carcols.dat`)

```text
car
bmw, 0,0,0, 1,1,1, 134,134,134, 10,10,10, 62,62,62, 112,112,112
end
```

Each triple is a GTA IV color palette index `(primary, secondary, specular)`.

---

## 6. Spawn Command (`server.lua` & `client.lua`)

`server.lua`:
```lua
RegisterCommand('bmw', function(src)
    if src == 0 then return end
    TriggerClientEvent('createCarAtPlayerPos', src, 'bmw')
end)
```

`client.lua`:
```lua
RegisterNetEvent('bmw:spawn')
AddEventHandler('bmw:spawn', function()
    TriggerEvent('createCarAtPlayerPos', 'bmw')
end)
```

---

## 7. Enable in Server Config

Add the resource to your server's `server.cfg`:

```cfg
ensure bmw
```

Then restart `FourMServer.exe` (or run `ensure bmw` in the server console). Players automatically download `stream/bmw.wft` and `stream/bmw.wtd` over HTTP on connect.

---

## 8. Important Note on Current `FourMClient.dll` Streaming

- **`FourMClient.dll`'s `rage::fiPackfile` hook (`RegisterStreamedAssets` in `gtaiv_adapter.cpp`)** currently intercepts and overrides `.wft`/`.wtd` files from every resource's `stream/` folder **by filename**.
- **Existing GTA IV model slots** (e.g. `schafter.wft`, `admiral.wft`, `supergt.wft`, `turismo.wft`, `infernus.wft`) work immediately out of the box.
- **Brand-new addon model names** (like `bmw`) require `vehicles.ide`, `handling.dat`, and `carcols.dat` to also be registered in GTA IV's model table (`IsModelInCdimage(GetHashKey("bmw"))` must return `true`). Until runtime `data_file` mounting is added to `FourMClient.dll`, you can either:
  1. Register `bmw`'s `vehicles.ide` / `handling.dat` / `carcols.dat` lines in your GTA IV `common/data/` files on clients (true addon slot `bmw`), **or**
  2. Test the model immediately as a server-streamed override by keeping `stream/schafter.wft` + `stream/schafter.wtd`.
- **Pool limits:** `FourMClient.dll` already expands GTA IV 1.0.7.0's streaming memory & entity pools (`9/9` pools) and removes VRAM restrictions so large 6–15 MB custom vehicle packs stream cleanly without crashing.
