-- FourM overlay implementation of the VKRP DrawWindow interface.
-- The renderer owns the cursor while this menu is visible.
local menuGeneration = 0
DrawWindow = function(title, items, colors)
    menuGeneration = menuGeneration + 1
    local generation = menuGeneration
    menuactive, menuresult, currlist, currbutton = true, 0, 1, 0
    cursor = 1
    CreateThread(function()
        local pages = math.max(1, math.ceil(#items / 10))
        while menuactive and generation == menuGeneration do
            local visible = {}
            local first = (currlist - 1) * 10 + 1
            for i = first, math.min(first + 9, #items) do
                visible[#visible+1] = tostring(items[i]):gsub('~[%w]+~', '')
            end
            local selected, change = FourMMenuFrame(tostring(title):gsub('~[%w]+~', ''), visible, currlist, pages)
            if change ~= 0 then
                currlist = math.max(1, math.min(pages, currlist + change))
            end
            if selected < 0 then
                menuactive, cursor = false, 0
            elseif selected > 0 and visible[selected] then
                local index = first + selected - 1
                if items[index] ~= '~r~Cancel' then menuresult = index end
                menuactive, cursor = false, 0
            end
            if menuactive then Wait(0) end
        end
        if generation == menuGeneration then
            FourMMenuClose()
            cursor = 0
        end
    end)
end

