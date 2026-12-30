fx_version 'fourm-v1'
game 'gta4'
author 'FOURM / CitizenIV'
description 'CitizenIV HTML chat with slash command routing'

ui_page 'html/chat.html'

client_script 'chat_client.lua'
server_script 'chat_server.lua'

export 'printChatLine'

files {
    'html/chat.html',
    'html/chat.css',
    'html/chat.js'
}
