-- Client-side chat notification hook executed by FourMClient Lua runtime
RegisterNetEvent("fourm:notify")
AddEventHandler("fourm:notify", function(msg)
    Notify(tostring(msg))
end)
