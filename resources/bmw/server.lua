RegisterCommand('bmw', function(src)
    if src == 0 then return end
    TriggerClientEvent('createCarAtPlayerPos', src, 'bmw')
end)
