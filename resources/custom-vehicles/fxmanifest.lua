fx_version 'fourm-v1'
game 'gta4'
author 'FOURM'
description 'Custom vehicle streaming template (WFT/WTD + vehicles.ide + handling)'

files {
    'vehicles.ide',
    'handling.dat'
}

data_file 'VEHICLE_METADATA_FILE' 'vehicles.ide'
data_file 'HANDLING_FILE' 'handling.dat'

client_script 'client.lua'
