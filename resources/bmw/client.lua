-- BMW i7 addon vehicle client helper
RegisterNetEvent('bmw:spawn')
AddEventHandler('bmw:spawn', function()
    TriggerEvent('createCarAtPlayerPos', 'bmw')
end)
