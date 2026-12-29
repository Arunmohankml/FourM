#include "fourm_client/client_lua.hpp"
#include "fourm_client/gtaiv_adapter.hpp"
#include "fourm/udp_socket.hpp"
#include <iostream>

// Pipe only disposable fixture data between the actual x86 Lua VM and UDP test.
int main(int argc, char** argv) {
    using namespace fourm::client;
    if (argc != 3 && argc != 4) return 1;
    float velocity[3]{};
    NativeCallContext context{};
    context.vectorOutputs[0]=velocity;
    context.vectorValues[0][2]=4.5f;
    context.dataCount=1;
    context.FinishVectors();
    if (velocity[2]!=4.5f || context.dataCount) return 51;
    GTAIVAdapter adapter;
    ClientLuaRuntime runtime(adapter);
    if (!runtime.Init(argv[1])) return 2;
    runtime.SetLocalPlayerInfo(17, "TestLocal");
    if (argc == 4 && std::string(argv[3]) == "--sprites") {
        if (!runtime.RunString(R"(
            drawn, polled = 0, 0
            CreateThread(function()
                while true do
                    DrawSprite(0,0,0,1,1,0,255,255,255,255)
                    drawn=drawn+1
                    Wait(0)
                end
            end)
            CreateThread(function()
                while true do polled=polled+1 Wait(0) end
            end)
        )")) return 60;
        auto start=fourm::UdpSocket::NowMs();
        for (int i=0;i<120;++i) runtime.Tick(start+i*8);
        if (!runtime.RunString("assert(drawn==120 and polled==60)")) return 61;
        std::cout<<"PASS 120 sprite submissions in 120 game ticks"<<std::endl;
        return 0;
    }
    if (argc == 4 && std::string(argv[3]) == "--nui") {
        runtime.SetCurrentResource("inventory");
        if (!runtime.RunString(R"(
            assert(GetDistanceBetweenCoords3d(0,0,0,3,4,0)==5)
            assert(GetDistanceBetweenCoords2d(3,4,0,0)==5)
            assert(Vdist2(0,0,0,3,4,0)==25)
            calls, other = 0,0
            RegisterNUICallback("close",function(data,cb)
                assert(GetCurrentResourceName()=="inventory" and data.id==7)
                calls=calls+1
                Wait(30)
                assert(GetCurrentResourceName()=="inventory")
                calls=calls+1
                cb({ok=true})
            end)
        )")) return 41;
        runtime.SetCurrentResource("phone");
        if (!runtime.RunString("AddEventHandler('__cfx_nui:close',function() other=other+1 end)")) return 42;
        runtime.QueueNuiCallback("inventory","close",R"({"id":7})",1);
        auto t=fourm::UdpSocket::NowMs();
        runtime.Tick(t);
        if (!runtime.RunString("assert(calls==1 and other==0)")) return 43;
        runtime.Tick(t+50);
        if (!runtime.RunString("assert(calls==2 and other==0 and GetCurrentResourceName()=='phone')")) return 44;
        std::cout << "PASS NUI callback yield, isolation and proximity checks" << std::endl;
        return 0;
    }
    if (argc == 4 && std::string(argv[3]) == "--menu") {
        if(!runtime.RunString("assert(loadfile(os.getenv('FOURM_MENU_UTIL') or 'dist/FourM-VKRP-Server/resources/rp/util.lua'))")) return 29;
        if(!runtime.RunFile(argv[2])) return 30;
        if(!runtime.RunString(R"(
            frames,closes=0,0
            function FourMMenuFrame(title,items,page,pages)
                frames=frames+1
                assert(title=='Helper' and pages==2)
                if frames==1 then assert(page==1 and #items==10) return 0,1 end
                assert(page==2 and #items==2)
                return 2,0
            end
            function FourMMenuClose() closes=closes+1 end
            local a={} for i=1,12 do a[i]='Item '..i end
            DrawWindow('~r~Helper',a)
            assert(menuactive and menuresult==0)
        )")) return 31;
        auto now=fourm::UdpSocket::NowMs();
        for(int i=0;i<5;i++) runtime.Tick(now+i*20);
        if(!runtime.RunString("assert(not menuactive and menuresult==12 and closes==1 and cursor==0); "
            "function FourMMenuFrame() return -1,0 end; DrawWindow('Cancel',{'A'})")) return 32;
        for(int i=5;i<10;i++) runtime.Tick(now+i*20);
        if(!runtime.RunString("assert(not menuactive and menuresult==0 and closes==2 and cursor==0)")) return 33;
        std::cout<<"PASS VKRP menu paging, selection, cancel and cleanup"<<std::endl;
        return 0;
    }
    if (argc == 4 && std::string(argv[3]) == "--world") {
        int ready=0, poses=0;
        runtime.SetSendServerEventCallback([&](const auto& name,const auto&) {
            if (name=="world:ready") ++ready;
            if (name=="world:pose") ++poses;
        });
        // The resource and event runtime are real. Replace only engine calls.
        if (!runtime.RunString(R"(
            made,removed,driven,walked=0,0,0,0
            worldClock=10
            GetGameTimer=function() return worldClock end
            local function yes() return true end
            local function noop() end
            local function create() made=made+1 return made end
            local function delete() removed=removed+1 end
            DoesCharExist,DoesVehicleExist,DoesObjectExist=yes,yes,yes
            IsPedRagdoll=function() return inRagdoll==true end
            rag,animated=0,0
            SwitchPedToRagdoll=function() rag=rag+1 inRagdoll=true end
            SwitchPedToAnimated=function() animated=animated+1 inRagdoll=false end
            IsModelInCdimage,HasModelLoaded=yes,yes
            IsThisModelAPed=function(m) return m==100 or m==102 end
            IsThisModelACar=function(m) return m==101 end
            IsThisModelAVehicle=IsThisModelACar
            CreateChar,CreateCar,CreateObject,CreateCharInsideCar=create,create,create,create
            DeleteChar,DeleteCar,DeleteObject=delete,delete,delete
            GetCharCoordinates=function() return 8.0,0.0,0.0 end
            GetCarCoordinates=GetCharCoordinates
            GetCarHeading,GetCharHeading,GetCharSpeed,GetCarSpeed=GetCharCoordinates,GetCharCoordinates,GetCharCoordinates,GetCharCoordinates
            TaskCarDriveWander=function() driven=driven+1 end
            TaskWanderStandard=function() walked=walked+1 end
            for k in string.gmatch('RequestModel MarkModelAsNoLongerNeeded SetCharInvincible LockCarDoors SetCarCanBeDamaged SetObjectCoordinates SetObjectHeading FreezeObjectPosition SetBlockingOfNonTemporaryEvents ClearCharTasks SetCarCoordinatesNoOffset SetCarHeading SetCharCoordinatesNoOffset SetCharHeading SetCharVelocity SetCarForwardSpeed TaskGoStraightToCoord','%S+') do _G[k]=noop end
        )")) return 20;
        if (!runtime.LoadDownloadedResources(argv[2])) return 21;
        auto t=fourm::UdpSocket::NowMs();
        for(int i=0;i<2;i++) {
            runtime.DispatchNetEvent("world:in", R"([1,"ped",100,0,8,0,0,0,0,1,true])");
            runtime.DispatchNetEvent("world:in", R"([2,"traffic",101,102,8,0,0,0,0,1,true])");
            runtime.DispatchNetEvent("world:in", R"([3,"prop",103,0,8,0,0,0,0,0,false])");
            runtime.Tick(t+=60);
        }
        if (!runtime.RunString("worldClock=200")) return 55;
        runtime.Tick(t+=60);
        if (poses!=2) return 56;
        if (!runtime.RunString("worldClock=1100")) return 57;
        runtime.Tick(t+=60);
        if (poses!=4) return 58;
        runtime.DispatchNetEvent("world:in", R"([1,"ped",100,0,8,0,0,0,0,2,false])");
        runtime.Tick(t+=60);
        runtime.DispatchNetEvent("world:motion", R"([1,2,8,0,0,0,0,true])");
        runtime.DispatchNetEvent("world:motion", R"([1,1,8,0,0,0,0,false])");
        runtime.Tick(t+=60);
        runtime.DispatchNetEvent("world:motion", R"([1,2,8,0,0,0,0,false])");
        runtime.Tick(t+=60);
        if (!runtime.RunString("assert(rag==1 and animated==1)")) return 23;
        for(int i=1;i<=3;i++) runtime.DispatchNetEvent("world:out","["+std::to_string(i)+"]");
        runtime.Tick(t+=60);
        if (!runtime.RunString("assert(made==4 and removed==4 and driven==1 and walked==1)") ||
            ready!=1 || poses<2) return 22;
        if (!runtime.RunString("worldClock=2500")) return 51;
        runtime.Tick(t+=60);
        if (ready!=2) return 52;
        runtime.DispatchNetEvent("world:subscribed","[]");
        if (!runtime.RunString("worldClock=5100")) return 53;
        runtime.Tick(t+=60);
        if (ready!=2) return 54;
        std::cout<<"PASS x86 world Lua lifecycle (stub GTA natives)"<<std::endl;
        return 0;
    }
    runtime.SetSendServerEventCallback([](const auto& name, const auto& args) {
        if (name == "ft_login:submit") std::cout << args << std::endl;
    });
    if (!runtime.LoadDownloadedResources(argv[2])) return 3;
    if (!runtime.RunString(R"(
        RequestStreamedTxd("fourm_absent_fixture")
        RequestStreamedTxd("fourm_absent_fixture")
        assert(not HasStreamedTxdLoaded("fourm_absent_fixture"))
        assert(GetPlayerId() == 0 and GetPlayerServerId(0) == 17)
        assert(GetPlayerFromServerId(17) == 0)
        AddEventHandler('login', function(entry)
            Wait(0)
            observed = entry
        end)
    )")) return 4;
    uint64_t now = fourm::UdpSocket::NowMs();
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.starts_with("{")) {
            runtime.QueueNuiCallback("login", "ft_login:LoginServer", line);
            runtime.QueueNuiCallback("login", "ft_login:LoginServer", line);
        } else if (line.starts_with("[")) {
            runtime.DispatchNetEvent("ft_login:result", line);
        } else if (line == "timeout") now += 9000;
        else return 5;
        runtime.Tick(now += 50);
        runtime.Tick(now += 50);
        if (line == "[1]" || line == "[2]") {
            if (!runtime.RunString("assert(observed == " + line.substr(1, 1) +
                " and __fourm_res_envs.login.loginform == 0)")) return 6;
            if (!runtime.RunString("local rp = __fourm_res_envs.rp; if rp then assert(rp.loginform == 0); "
                "if observed == 1 then assert(rp.RCustomisation) else assert(rp.cursor == 1) end end")) return 8;
            if (line == "[2]") {
                // The headless adapter cannot supply a GTA texture dictionary.
                for (int i = 0; i < 110; ++i) runtime.Tick(now += 100);
                if (!runtime.RunString("local rp=__fourm_res_envs.rp; if rp then assert(rp.cursor == 0) end")) return 9;
            }
            std::cout << "signed-in" << std::endl;
        } else if (!runtime.RunString("assert(not observed and __fourm_res_envs.login.loginform == 1)")) return 7;
    }
    return 0;
}
