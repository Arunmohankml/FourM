local chatInputActive = false

local function pushLine(name, color, message)
    SendNUIMessage({
        name = name or '',
        color = color or { 245, 166, 35 },
        message = tostring(message or '')
    })
end

local function closeChatUi()
    chatInputActive = false
    SetNuiFocus(false, false)
    SetPlayerControl(GetPlayerId(), true)
end

function printChatLine(name, color, message)
    pushLine(name, color, message)
end

RegisterNetEvent('chatMessage')
AddEventHandler('chatMessage', function(name, color, message)
    pushLine(name, color, message)
end)

RegisterNetEvent('fourm:notify')
AddEventHandler('fourm:notify', function(msg)
    local text = tostring(msg or '')
    Notify(text)
    pushLine('Server', { 0, 180, 255 }, text)
end)

RegisterNUICallback('chatResult', function(data, cb)
    closeChatUi()

    if data and type(data.message) == 'string' and #data.message > 0 then
        local msg = data.message
        local id = GetPlayerId()
        local name = GetPlayerName(id) or 'Player'
        TriggerServerEvent('chatMessageEntered', name, { 245, 166, 35 }, msg)
    end

    if cb then cb('ok') end
end)

CreateThread(function()
    while true do
        Wait(0)
        if not chatInputActive then
            if not IsPauseMenuActive() then
                local openSlash = IsGameKeyboardKeyJustPressed(53) -- / key
                local openChat = IsGameKeyboardKeyJustPressed(20) or IsGameKeyboardKeyJustPressed(21) -- T or Y
                if openChat or openSlash then
                    chatInputActive = true
                    SetPlayerControl(GetPlayerId(), false)
                    SendNUIMessage({
                        meta = 'openChatBox',
                        prefill = openSlash and '/' or ''
                    })
                    SetNuiFocus(true, false)
                end
            end
        elseif IsGameKeyboardKeyJustPressed(1) then -- ESC safety release
            SendNUIMessage({ meta = 'closeChatBox' })
            closeChatUi()
        end
    end
end)
