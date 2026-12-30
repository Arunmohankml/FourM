RegisterServerEvent('chatMessageEntered')
AddEventHandler('chatMessageEntered', function(name, color, message)
    local src = source
    local playerName = GetPlayerName(src)
    if not playerName or type(message) ~= 'string' then return end
    message = message:match('^%s*(.-)%s*$') or ''
    if #message == 0 then return end

    if type(color) ~= 'table' or #color ~= 3 then
        color = { 245, 166, 35 }
    end

    -- Slash commands: dispatch both CitizenIV chatMessage event and FourM RegisterCommand handlers.
    if message:sub(1, 1) == '/' and #message >= 2 then
        print('[Command] ' .. playerName .. ' (' .. tostring(src) .. '): ' .. message)
        local handled = false
        if type(ExecutePlayerCommand) == 'function' then
            handled = ExecutePlayerCommand(src, message:sub(2)) == true
        end
        if not handled then
            TriggerEvent('chatMessage', src, playerName, message)
            if not WasEventCanceled() then
                TriggerClientEvent('chatMessage', src, 'System', { 255, 85, 85 }, '^1Unknown command: ' .. message)
            end
        end
        return
    end

    TriggerEvent('chatMessage', src, playerName, message)
    if not WasEventCanceled() then
        TriggerClientEvent('chatMessage', -1, playerName, color, message)
    end
    print('[Chat] ' .. playerName .. ': ' .. message)
end)

AddEventHandler('playerJoining', function(name)
    local src = source
    local pname = tostring(name or GetPlayerName(src) or ('Player ' .. tostring(src)))
    print('[chat] Player joined: ' .. pname .. ' (id=' .. tostring(src) .. ')')
    TriggerClientEvent('chatMessage', -1, '', { 0, 0, 0 }, '^2* ' .. pname .. ' joined Liberty City.')
end)

RegisterServerEvent('playerActivated')
AddEventHandler('playerActivated', function()
    local src = source
    local pname = GetPlayerName(src) or ('Player ' .. tostring(src))
    print('[Join] ' .. pname .. ' (' .. tostring(src) .. ') has joined the game.')
end)

AddEventHandler('playerDropped', function(reason)
    local src = source
    local pname = GetPlayerName(src) or ('Player ' .. tostring(src))
    print('[chat] Player left id=' .. tostring(src) .. ' reason=' .. tostring(reason))
    TriggerClientEvent('chatMessage', -1, '', { 0, 0, 0 }, '^2* ' .. pname .. ' left (' .. tostring(reason or 'disconnected') .. ').')
end)

AddEventHandler('rconCommand', function(commandName, args)
    if commandName == 'say' then
        local msg = table.concat(args, ' ')
        TriggerClientEvent('chatMessage', -1, 'console', { 0, 153, 255 }, msg)
        CancelEvent()
    elseif commandName == 'tell' then
        local target = tonumber(table.remove(args, 1))
        local msg = table.concat(args, ' ')
        if target then
            TriggerClientEvent('chatMessage', target, 'console', { 0, 153, 255 }, msg)
        end
        CancelEvent()
    end
end)

RegisterCommand('hello', function(source, args)
    TriggerClientEvent('chatMessage', source, 'Server', { 0, 180, 255 }, '^2Hello from FourM Liberty City Server!')
end)
