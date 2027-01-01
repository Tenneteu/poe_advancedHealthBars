#include "poe_advancedHealthBars.cpp"
#include <iostream>
#define CHECK(x) if(!(x)){std::cerr<<"FAILED "<<#x<<" at "<<__LINE__<<std::endl;return 1;}
static int value=10, areaId=4, watched=0, exists=1;
#pragma comment(lib,"d3d11.lib")
int main(int argc,char** argv) {
    std::cout<<std::unitbuf; // Keep what was printed if a test crashes.
    HostAbi host{};
    {
        // Time to kill: clock, deaths seen both ways, phases, range, pause and aliases.
        using namespace std::chrono_literals;
        bars::KillTimer k;
        auto t=Clock::now();
        std::vector<Entity> list(1);
        Entity player{};player.MaxHP=player.CurrentHP=100;
        auto make=[](uint32_t id,int rarity,uintptr_t life){
            Entity e{};e.Id=id;e.IsValid=true;e.EntityType=EntityType::Monster;e.Rarity=rarity;
            e.CurrentHP=e.MaxHP=10000;e.Components.Life=life;e.Path=L"Metadata/Monsters/Test/BossMap@79";return e;
        };
        bool paused=false,locked=false;
        auto at=[&](auto offset){k.sample(list,player,"Crypt",79,t+offset,paused,[&](const Entity&){return locked;});};
        auto close=[](double a,double b){return std::abs(a-b)<.001;};
        list[0]=make(1,3,11);
        at(0ms);at(5s);CHECK(!k.latest(15)); // Waiting before the first hit does not count.
        list[0].CurrentHP=9000;at(6s);
        list[0].CurrentHP=300;at(16s);
        list.clear();at(16100ms);CHECK(!k.latest(8));
        at(16500ms);
        CHECK(k.latest(8) && k.fresh.size()==1 && close(k.latest(8)->seconds,10.1) && k.latest(8)->gone);
        CHECK(k.latest(8)->area=="Crypt" && k.latest(8)->lastHp==300 && !k.latest(7));
        at(17s);CHECK(k.fresh.empty() && k.kills==1);
        // Area change keeps the result and drops running timers.
        k.clear();CHECK(k.latest(8) && k.tracks.empty());
        // Life 0 ends it at once. Untargetable phases count and are measured apart.
        list={make(2,3,12)};at(20s);list[0].CurrentES=0;list[0].CurrentHP-=1;at(21s);
        locked=true;at(23s);locked=false;at(24s);
        list[0].CurrentHP=0;at(25s);
        CHECK(close(k.latest(8)->seconds,4) && close(k.latest(8)->untargetable,2) && !k.latest(8)->gone && k.kills==2);
        at(26s);CHECK(k.kills==2);
        // A boss that leaves for a phase and returns keeps its first start.
        k.clear();list={make(3,3,13)};at(30s);list[0].CurrentHP=5000;at(31s);
        auto boss=list;list.clear();at(33s);at(34s);CHECK(close(k.latest(8)->seconds,2));
        list=boss;at(40s);CHECK(!k.latest(8));
        list[0].CurrentHP=0;at(41s);CHECK(close(k.latest(8)->seconds,10));
        // Out of range is not a kill, and the timer goes on when it is back.
        k.clear();list={make(4,2,14)};at(50s);list[0].CurrentHP=5000;at(51s);
        boss=list;list.clear();player.GridPositionX=500;at(52s);at(53s);CHECK(!k.latest(4));
        player.GridPositionX=0;at(54s);CHECK(!k.latest(4));
        list=boss;at(55s);list[0].CurrentHP=0;at(56s);
        CHECK(close(k.latest(4)->seconds,5) && k.latest(12)->rarity==2 && k.latest(8)->rarity==3);
        // Pause stops the clock. The player's death starts over.
        k.clear();list={make(5,3,15)};at(60s);list[0].CurrentHP=5000;at(61s);
        paused=true;at(62s);at(90s);paused=false;at(91s);
        list[0].CurrentHP=0;at(92s);CHECK(close(k.latest(8)->seconds,2));
        k.clear();list={make(6,3,16)};at(100s);list[0].CurrentHP=5000;at(101s);
        player.CurrentHP=0;at(102s);CHECK(k.tracks.empty());player.CurrentHP=100;
        list[0].CurrentHP=10000;at(110s);list[0].CurrentHP=9000;at(111s);list[0].CurrentHP=0;at(113s);
        CHECK(close(k.latest(8)->seconds,2));
        // Several IDs of one monster are one kill, and none while an ID still lives.
        k.clear();auto kills=k.kills;list={make(7,3,17),make(8,3,17)};at(120s);
        for(auto& e:list)e.CurrentHP=5000;
        at(121s);list.pop_back();at(122s);at(123s);CHECK(k.kills==kills);
        list[0].CurrentHP=0;at(124s);CHECK(k.kills==kills+1 && close(k.latest(8)->seconds,3));
        // The life curve: one point about every 0.1 s, the end included, uniques only, and whole after a phase.
        k.clear();list={make(20,3,30),make(21,2,31)};at(200s);
        for(int i=0;i<=20;++i){for(auto& e:list)e.CurrentHP=9000-i*100;locked=i==10;at(201s+i*50ms);}
        locked=false;for(auto& e:list)e.CurrentHP=0;at(202050ms);
        {
            CHECK(k.fresh.size()==2);
            auto& unique=k.fresh[k.fresh[0].rarity==3?0:1];auto& rare=k.fresh[k.fresh[0].rarity==3?1:0];
            CHECK(rare.curve.empty() && unique.curve.size()==12 && !k.latest(8)->curve.size());
            CHECK(close(unique.curve[0].time,0) && unique.curve[0].hp==9000 && close(unique.curve[5].time,.5) && unique.curve[5].hp==8000 && unique.curve[5].locked);
            CHECK(close(unique.curve.back().time,1.05) && unique.curve.back().hp==0);
        }
        // Buffs and stats: all at the first hit, then changes only. A failed read and the running time change nothing.
        {
            k.clear();player.CurrentHP=100;list={make(30,3,40)};
            int step=0,called=0;
            auto sample=[&](auto offset){k.sample(list,player,"Crypt",79,t+offset,false,[](const Entity&){return false;},
                [&](const Entity&,bars::KillTimer::State& s){
                    ++called;
                    if(step==2)return false;
                    s[{'s',"302"}]={step>=1?-52:0};
                    s[{'b',"shield_phase"}]={1,1,9.f-step};
                    if(step==1 || step==3)s[{'b',"curse"}]={1,1,5};
                    return true;
                });};
            sample(300s);CHECK(!called);
            list[0].CurrentHP=9000;sample(301s);sample(301050ms);CHECK(called==1);
            for(step=1;step<5;++step)sample(301s+step*100ms);
            list[0].CurrentHP=0;sample(302s);
            auto& h=k.fresh.at(0).history;auto& c=h.changes;
            CHECK(called==5 && h.reads==4 && c.size()==5 && k.latest(8)->history.changes.empty());
            CHECK(c[0].action=='+' && c[0].name=="shield_phase" && c[1].name=="302" && c[1].value.value==0 && close(c[1].time,0));
            CHECK(c[2].action=='+' && c[2].name=="curse" && close(c[2].time,.1));
            CHECK(c[3].action=='=' && c[3].name=="302" && c[3].value.value==-52);
            CHECK(c[4].action=='-' && c[4].name=="curse" && close(c[4].time,.4));
            // Cost of the comparison alone, with more values than a boss has.
            bars::KillTimer::History many;
            auto began=Clock::now();
            for(int i=0;i<1000;++i) {
                bars::KillTimer::State s;
                for(int j=0;j<300;++j)s[{'s',std::to_string(j)}]={j<3?i:j};
                many.update(i*.1,std::move(s));
            }
            auto us=std::chrono::duration<double,std::micro>(Clock::now()-began).count()/1000;
            CHECK(many.changes.size()==300+999*3);
            std::cout<<"PASS - buff and stat history, "<<us<<" us per comparison of 300 values\n";
            k.clear();
        }
        // Never damaged, friendly and invalid entities never count.
        k.clear();kills=k.kills;list={make(9,3,18),make(10,3,19)};list[1].EntityState=EntityState::MonsterFriendly;
        at(130s);list[1].CurrentHP=5;at(131s);list.clear();at(132s);at(133s);CHECK(k.kills==kills);
        CHECK(k.text(0)=="0.0 s" && k.text(12.34)=="12.3 s" && k.text(59.96)=="1 m 00.0 s" && k.text(83.45)=="1 m 23.5 s");
        std::cout<<"PASS - time to kill: vanish, zero life, phases, range, pause, player death and aliases\n";

        using Names=bars::MonsterNames;
        std::string hash(64,'a');
        auto json="{\"entries\":[[\""+hash+"\",\"Other\",1,\""+hash+"\",false,0,[\"balance/x\"]],[\""+hash+
            "\",\"Count \\\"G\\\" \\u00e9\",4,\""+hash+"\",false,0,[\"balance/worldareas/MapA/Name\",\"balance/npcs/A/Name\",\"balance/monstervarieties/Metadata/Monsters/A/B/Name\"]]]}";
        CHECK(Names::find(json,"monstervarieties/Metadata/Monsters/A/B")=="Count \"G\" \xC3\xA9" && Names::find(json,"worldareas/MapA")=="Count \"G\" \xC3\xA9");
        CHECK(Names::find(json,"monstervarieties/Metadata/Monsters/A").empty() && Names::find("","x").empty());
        CHECK(Names::key(L"Metadata/Monsters/A/DoryaniPastMap@79")=="Metadata/Monsters/A/DoryaniPastMap");
        CHECK(Names::fromPath("Metadata/Monsters/A/DoryaniPastMap_")=="Doryani Past Map" && Names::fromPath("")=="Unknown");
        {
            Names none;
            CHECK(none.area({},"MapWillowPond")=="Willow Pond" && none.area({},"")=="Unknown map" && none.area({},"Map")=="Map");
        }
        if(argc>1) {
            Names names;
            auto resolve=[&](const wchar_t* path){
                auto shown=names.monster(argv[1],path);
                if(names.job.valid()){names.job.wait();shown=names.monster(argv[1],path);}
                return shown;
            };
            auto before=Clock::now();
            auto doryani=resolve(L"Metadata/Monsters/Doryani/DoryaniInThePast/DoryaniPastMap@79");
            auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-before).count();
            auto mech=resolve(L"Metadata/Monsters/DoryaniMechSuit/DoryaniMechMap@79");
            std::cout<<"Names: "<<doryani<<" / "<<mech<<" in "<<ms<<" ms\n";
            CHECK(doryani.find("Doryani")==0 && doryani!="Doryani Past Map" && !mech.empty() && mech!="Doryani Mech Map");
            names.area(argv[1],"MapKingdomsEdge");names.job.wait();
            CHECK(names.area(argv[1],"MapKingdomsEdge")=="Deserted");
            CHECK(resolve(L"Metadata/Monsters/Nothing/NoSuchThing@1")=="No Such Thing");
        }
        std::cout<<"PASS - monster names from the text catalog and from the path\n";
    }
    {
        Entity a{},b{};
        a.Path=L"Metadata/Monsters/Doryani/DoryaniInThePast/DoryaniPastMap@79";
        b.Path=L"Metadata/Monsters/DoryaniMechSuit/DoryaniMechMap@79";
        bars::BarItem rider{&a,500,500,3},suit{&b,500,580,3};
        a.GridPositionX=517.884155f;a.GridPositionY=2036.09375f;
        b.GridPositionX=517.5f;b.GridPositionY=2035.5f;
        auto hidden=[&]{return bars::behindMech(rider,suit,200,60);};
        CHECK(hidden() && !bars::behindMech(suit,rider,200,60));
        a.GridPositionX+=8;CHECK(!hidden());
        suit.y=505;CHECK(hidden());
        suit.x=720;CHECK(!hidden());
        suit.x=500;a.GridPositionX+=86;CHECK(!hidden());
        a.GridPositionX=b.GridPositionX;CHECK(hidden());
        b.Path=L"Metadata/Monsters/Other";CHECK(!hidden());
        std::cout<<"PASS - Doryani mounted, separating, split, rejoined and unrelated unique\n";
    }
    {
        using namespace std::chrono_literals;
        bars::DamageMeter meter;
        std::vector<Entity> enemies(6);
        for(int i=0;i<6;i++) {
            auto& e=enemies[i];e.Id=i+1;e.IsValid=true;e.EntityType=EntityType::Monster;
            e.CurrentHP=e.MaxHP=10000;e.CurrentES=e.MaxES=100;
            e.Components.Life=i<5?1:2;e.Components.Render=i<5?10:20;
        }
        auto t=Clock::now();
        {
            bars::DamageMeter m;
            auto sample=[&](auto offset,bool pause){m.sample(enemies,t+offset,pause,1,2,1);};
            sample(0ms,false);
            enemies.back().CurrentHP-=100;
            sample(100ms,false);
            sample(150ms,true);sample(29s,true);
            CHECK(m.paused && m.display=="100" && !m.idle);
            sample(30150ms,false);
            CHECK(!m.paused && m.last==t+150ms && m.dps(1)==100 && m.refreshAt==t+300ms);
            sample(31099ms,false);CHECK(!m.idle);
            sample(31100ms,false);CHECK(m.idle && m.display=="100" && !m.dps(1));
            sample(32s,true);m.clear();CHECK(!m.paused && m.pausedTime==Clock::duration{});
            enemies.back().CurrentHP+=100;
        }
        meter.update(enemies,t);CHECK(meter.dps(1)==0 && meter.previous.groups.size()==2);
        for(auto& e:enemies){e.CurrentHP-=1000;e.CurrentES=0;}
        meter.update(enemies,t+100ms);CHECK(meter.dps(1)==2200);
        enemies.erase(enemies.begin(),enemies.begin()+4);
        enemies[0].CurrentHP=0;enemies[1].CurrentHP+=100;
        meter.update(enemies,t+300ms);CHECK(meter.dps(1)==11200);
        meter.update({},t+500ms);CHECK(meter.dps(1)==11200);
        meter.update(enemies,t+1100ms);CHECK(meter.dps(1)==9000);
        meter.update(enemies,t+1300ms);CHECK(meter.dps(1)==0);
        CHECK(meter.dps(2)==5600 && meter.dps(5)==2240 && meter.dps(10)==1120);
        meter.update(enemies,t+5300ms);
        CHECK(meter.dps(5)==0 && meter.dps(10)==1120);
        meter.update(enemies,t+10100ms);CHECK(meter.dps(10)==900);
        meter.update(enemies,t+10300ms);CHECK(meter.dps(10)==0 && meter.losses.empty());
        std::cout<<"PASS - instant DPS window changes, per-second averages and 10 second expiry\n";
        meter.clear();
        meter.update(enemies,t,1,10);
        CHECK(!meter.idle && meter.display=="0");
        enemies.back().CurrentHP-=100;
        meter.update(enemies,t+100ms,1,10);
        CHECK(meter.display=="100");
        enemies.back().CurrentHP-=200;
        meter.update(enemies,t+200ms,1,10);
        CHECK(meter.display=="100" && meter.dps(1)==300);
        meter.update(enemies,t+5199ms,1,10);
        CHECK(!meter.idle && meter.display=="0");
        meter.update(enemies,t+5200ms,1,10);
        CHECK(meter.idle && meter.display=="300");
        meter.update(enemies,t+11s,1,10);
        CHECK(meter.idle && meter.display=="300");
        enemies.back().CurrentHP-=400;
        meter.update(enemies,t+11001ms,1,10);
        CHECK(!meter.idle && meter.display=="400");
        meter.update(enemies,t+11002ms,10,1);
        CHECK(meter.display=="40");
        enemies.back().CurrentHP-=500;
        meter.update(enemies,t+11101ms,10,1);
        CHECK(meter.display=="40");
        meter.update(enemies,t+11102ms,10,1);
        CHECK(meter.display=="90");
        meter.update(enemies,t+16101ms,10,1);
        CHECK(meter.idle && meter.display=="90");
        meter.clear();CHECK(!meter.idle && !meter.hasDamage && meter.display=="0");
        std::cout<<"PASS - display interval, final hit, idle timeout, resume and reset\n";
        for(int delay:{1,3,10}) {
            meter.clear();
            auto sample=[&](auto when){meter.update(enemies,when,1,10,delay);};
            sample(t);
            enemies.back().CurrentHP-=123;
            sample(t+100ms);
            auto deadline=t+100ms+std::chrono::seconds(delay);
            sample(deadline-1ms);CHECK(!meter.idle);
            sample(deadline);CHECK(meter.idle && meter.display=="123");
            enemies.back().CurrentHP-=42;
            sample(deadline+1ms);CHECK(!meter.idle && meter.display=="42");
        }
        meter.update(enemies,t+12s,1,10,1);CHECK(meter.idle);
        meter.update(enemies,t+12s,1,10,10);CHECK(!meter.idle);
        std::cout<<"PASS - configurable DPS idle delay, live adjustment and immediate resume\n";
        CHECK(meter.compact(23450)=="23.45K" && meter.compact(331870)=="331.87K");
        CHECK(meter.compact(3210000)=="3.21M" && meter.compact(999999)=="1.00M");
        std::cout<<"PASS - rolling DPS, duplicate aliases, separate targets, death, recovery, expiry and units\n";
    }
    {
        bars::Options opt;
        Vital life{};life.Valid=true;life.Total=2178;life.ReservedFlat=1443;
        CHECK(opt.usableLife(2178,735,life)==735 && opt.usableLife(2178,300,life)==735);
        life.ReservedFlat=0;life.ReservedPercent=6625;
        CHECK(opt.usableLife(2178,735,life)==735);
        life.Valid=false;CHECK(opt.usableLife(2178,300,life)==2178);
        opt.autoReserve=false;opt.reservedPct=0;CHECK(opt.usableLife(2178,300,life)==2178);
        opt.reservedPct=100;CHECK(opt.usableLife(2178,1,life)==1);
        opt.reservedPct=66;CHECK(opt.usableLife(2178,300,life)==741);
        opt.reservedPct=66.25f;CHECK(opt.usableLife(2178,300,life)==735);
        opt.ignoreReserved=false;CHECK(opt.usableLife(2178,735,life)==2178);
        std::cout<<"PASS - 735 usable life, damage, missing reservations, override and disabled mode\n";
        bars::Profiles legacy;
        for(auto& g:legacy.groups)g.offset=8;
        legacy.groups[3].offset=18;
        std::stringstream raw;legacy.save(raw);
        auto old=raw.str();old.replace(old.find("AHB7"),4,"AHB6");
        std::istringstream input(old);
        bars::Profiles migrated;CHECK(migrated.load(input));
        for(int i=0;i<7;++i) {
            CHECK(migrated.groups[i].offset==(i==3?10:0));
            CHECK(bars::preset(i).offset==0 && bars::preset(i).screenOffset(1)==150);
            CHECK(bars::preset(i).screenOffset(1440.f/1080)==200);
        }
        migrated.groups[0].offset=8;
        migrated.groups[1].offset=-150;
        std::stringstream saved;migrated.save(saved);
        bars::Profiles again;CHECK(again.load(saved));
        CHECK(again.groups[0].screenOffset(1)==158 && again.groups[1].screenOffset(1)==0);
        CHECK(again.groups[2].offset==0 && again.groups[3].offset==10);
        std::cout<<"PASS - 150 px baseline, reset, scaling and one-time offset migration\n";
        bars::Profiles p;
        p.groups[2].width=147;p.groups[1].segments=6;p.groups[6].enabled=true;
        p.party.insert("Party member");p.groups[5].enabled=true;
        p.hidden.insert("Metadata/Monsters/Test");p.cull=true;p.smooth=true;
        std::stringstream buf;p.save(buf);
        bars::Profiles q;CHECK(q.load(buf));
        CHECK(q.groups[2].width==147 && q.groups[1].segments==6 && q.cull && q.smooth);
        Entity e{};e.Id=9;e.IsValid=true;e.CurrentHP=e.MaxHP=100;
        e.EntityType=EntityType::Player;e.PlayerName=L"Party member";
        CHECK(q.classify(e,9)==6 && q.classify(e,10)==5);
        e.PlayerName=L"Other";CHECK(q.classify(e,10)==-1);
        e.EntityType=EntityType::Monster;e.Path=L"Metadata/Monsters/Test@64";
        CHECK(q.classify(e,10)==-1);
        e.Path=L"Metadata/Monsters/Other";e.Rarity=3;
        CHECK(q.classify(e,10)==3);
        e.EntityState=EntityState::MonsterFriendly;CHECK(q.classify(e,10)==4);
        bars::Animation a;a.step(q,100,100,1,.016f);a.step(q,120,100,.5f,.016f);
        CHECK(a.x>100 && a.x<120 && a.tail>.5f && a.alpha>0 && a.alpha<1);
        std::cout<<"PASS - group settings, party, hidden types, smoothing, trail and fade\n";
    }
    bars::Motion m;
    auto sample=[&](int ms,float x){
        float y=100;
        m.update(x,y,Clock::time_point{}+std::chrono::milliseconds(ms));
        return x;
    };
    CHECK(sample(0,100)==100 && sample(66,133)==133);
    CHECK(std::abs(sample(98,133)-149)<.1f && sample(132,166)==166);
    CHECK(sample(250,166)==166 && sample(270,500)==500 && sample(290,500)==500);
    CHECK(sample(320,400)==400 && std::abs(sample(345,400)-360)<.01f);
    std::cout<<"PASS - repeated frames, stop, jump, reverse and prediction bound\n";
    bars::Meter meter;
    Buff sr; sr.Name="soulrend"; sr.SourceEntityId=662; sr.TotalTime=1.5f;
    Buff gain; gain.Name="decay_gain";
    for(int i=0;i<11;++i) {
        sr.TimeLeft=1.5f-i*.1f;
        meter.sample(4000-200*i,{sr,gain},662);
    }
    CHECK(meter.span==0);
    for(int i=0;i<11;++i) {
        sr.TimeLeft=1.5f-i*.1f;
        meter.sample(4000-200*i,{sr},662);
    }
    meter.sample(0,{sr},662);
    CHECK(meter.span==1 && meter.rate==2000 && meter.duration==1.5f);
    bars::Options cfg;cfg.rate=meter.rate;cfg.duration=meter.duration;
    CHECK(cfg.fill(-1)==0 && cfg.fill(0)==0 && cfg.fill(1500)==.5f && cfg.fill(4000)==1);
    meter={};
    for(int i=0;i<12;++i) {
        sr.TimeLeft=1.5f-(i%4)*.1f;
        meter.sample(4000-200*i,{sr},662);
    }
    CHECK(meter.span==0);
    std::cout<<"PASS - bar fill and calibration, gain, depletion and refresh guards\n";
    host.version=PLUGIN_SDK_VERSION; host.size_bytes=sizeof(host);
    {
        static int panel=0;
        HostAbi mock=host;
        mock.inventory.get=[](int id,InventoryAbi* inv){
            if(panel!=id)return 0;
            inv->grid_valid=1;inv->total_boxes_x=10;inv->total_boxes_y=8;return 1;
        };
        mock.inventory.enumerate=[](PsdkInventoryVisitorFn cb,void* data){
            InventoryAbi inv{};inv.grid_valid=1;inv.total_boxes_x=12;inv.total_boxes_y=5;
            cb(&inv,data);
        };
        mock.enumerate_stash_tabs=[](int domain,PsdkStashTabVisitorFn,void*,StashTabAbi*){
            return panel==2 && domain==PSDK_STASH_DOMAIN_GUILD?0:-1;
        };
        mock.atlas.get_panel=[]()->uintptr_t{return 123;};
        mock.ui.is_visible=[](uintptr_t addr){return int(panel==3 && addr==123);};
        PluginSDK::Context ctx{};
        ctx.Inventory.Init(&mock.inventory,&mock);ctx.Game.Init(&mock.game,&mock);
        ctx.Atlas.Init(&mock.atlas,&mock);ctx.Ui.Init(&mock.ui,&mock);
        bars::PanelOptions p;
        auto hidden=[&]{return bars::PanelFilter::check(&ctx,p);};
        CHECK(hidden());p.inventory=false;CHECK(!hidden());p.inventory=true;
        panel=2;CHECK(hidden());p.stash=false;CHECK(!hidden());
        panel=PSDK_INVENTORY_ID_RITUAL_SHOP;CHECK(hidden());p.ritual=false;CHECK(!hidden());
        panel=PSDK_INVENTORY_ID_NPC_SHOP;CHECK(hidden());p.vendor=false;CHECK(!hidden());
        p.inventory=false;panel=3;CHECK(hidden());p.atlas=false;CHECK(!hidden());
        std::cout<<"PASS - panel toggles and backpack precedence\n";
    }
    static int skills=0;
    host.ui_find_elements=[](uintptr_t,const char* text,int kind,int,int visible,uintptr_t* out,int cap){
        if(!skills || !visible || !cap)return 0;
        if(skills<=3 && kind==PSDK_UI_MATCH_STRING_ID && std::string_view(text)==(skills==2?"ATLAS SKILLS":"Atlas Skills")){
            out[0]=555;return 1;
        }
        if(skills>=4 && kind==PSDK_UI_MATCH_CONTROL_NAME_PREFIX && std::string_view(text)=="atlas_"){
            out[0]=556;return 1;
        }
        return 0;
    };
    host.ui_get_control_name=[](uintptr_t,char* buf,size_t cap)->size_t{
        const char* text=skills==4?"atlas_passive_tree_panel":"atlas_skills_button";
        if(buf && cap>strlen(text))strcpy_s(buf,cap,text);
        return strlen(text);
    };
    host.game.get_screen_size=[](float* w,float* h){*w=3440;*h=1440;};
    host.compute_screen_rects=[](const uintptr_t*,int n,PsdkScreenRectAbi* out){
        if(!n)return 0;
        out[0].ok=1;out[0].x=skills==3?50:1620;out[0].y=20;out[0].w=200;out[0].h=40;
        return 1;
    };
    host.game.is_in_game=[](){return 1;};
    static bool treeOpen=false,gamePaused=false;
    host.game.get_snapshot=[](SnapshotAbi* a){a->is_skill_tree_visible=treeOpen;a->is_paused=gamePaused;a->area_change_counter=areaId; a->player_components.actor=1;};
    host.entities.get_player=[](EntityInfoAbi*,ComponentAddressesAbi* c){c->actor=1;};
    host.entities.watch=[](uint32_t){++watched;};
    host.entities.unwatch=[](uint32_t){--watched;};
    host.entities.find_by_id=[](uint32_t id,EntityInfoAbi* e,ComponentAddressesAbi* c){
        e->is_valid=1; e->id=id; e->entity_type=PSDK_ENTITY_TYPE_MONSTER; e->hp_current=250;
        c->stats=2; c->buffs=3; return exists;
    };
    host.memory.read_string=[](uintptr_t addr,char* out,size_t n){
        const char* s=addr==1?"Soul Rend":addr==2?"Decay":"Fire";
        if(out) strcpy_s(out,n,s);
        return strlen(s)+1;
    };
    static int reads=0,phase=0;
    host.components.enumerate_buffs=[](uintptr_t,PsdkBuffVisitorFn cb,void* u){
        ++reads;
        BuffAbi b{}; b.name_addr=2; b.charges=1; b.effectiveness=short(value); cb(&b,u); cb(&b,u);
    };
    host.components.enumerate_stats=[](uintptr_t,PsdkStatVisitorFn cb,void* u){
        cb(417,value,PSDK_STAT_SOURCE_BUFFS,u);
    };
    host.components.enumerate_active_skills=[](uintptr_t,PsdkActiveSkillVisitorFn cb,void* u){
        ActiveSkillAbi s{}; s.name_addr=1; s.skill_details_addr=10; cb(&s,u); s.name_addr=3; cb(&s,u);
    };
    host.enumerate_skill_stats=[](uintptr_t,PsdkSkillStatVisitorFn cb,void* u){cb(1,111,123456,u);};
    HMODULE module=LoadLibraryW(L"Plugins\\poe_advancedHealthBars\\poe_advancedHealthBars.dll");
    CHECK(module);
    auto make=reinterpret_cast<decltype(&CreatePlugin)>(GetProcAddress(module,"CreatePlugin"));
    auto attach=reinterpret_cast<decltype(&PluginSDK_AttachHost)>(GetProcAddress(module,"PluginSDK_AttachHost"));
    auto destroy=reinterpret_cast<decltype(&DestroyPlugin)>(GetProcAddress(module,"DestroyPlugin"));
    CHECK(make && attach && destroy);
    auto plugin=make();
    attach(plugin,&host,".");
    CHECK(std::string(plugin->GetName())=="Advanced Health Bars");
    cfg.damagePerPoint=10;
    CHECK(cfg.coverageFill(1000,10000)==1 && cfg.coverageFill(1000,20000)==.5f);
    CHECK(cfg.singleCovers(1000,10000,0) && !cfg.singleCovers(1000,10000,1));
    CHECK(cfg.coverageFill(4000,40000)==1 && !cfg.singleCovers(4000,40000,0));
    cfg.margin=20;
    CHECK(std::abs(cfg.coverageFill(1000,10000)-.8f)<.001f);
    CHECK(cfg.coverageFill(-1,500)==0);
    std::cout<<"PASS - HP coverage, shield, single debuff cap and margin\n";
    plugin->OnEnable(true); plugin->DrawUI(); plugin->OnDisable(); destroy(plugin);
    FreeLibrary(module);
    std::cout<<"PASS - DLL load, attach, lifecycle and unload\n";
    Probe p;
    PluginSDK_AttachHost(&p,&host,".");
    p.scan(); p.begin(7); p.tick(p.start); p.tick(p.start);
    CHECK(p.count==1 && watched==1 && p.effects.size()==2 && p.matched==1);
    CHECK(p.data.find("skill\tSoul Rend#1@slot0\t1\t111\t123456")!=std::string::npos);
    value=200; p.tick(p.next); value=5; p.tick(p.next);
    CHECK(p.ranges.at(Key(1,417)).changes==2 && p.effects.front().Effectiveness==5);
    exists=0; p.tick(p.next); CHECK(!p.running && !watched && p.count==3);
    p.save(); CHECK(p.saved.find("Saved")==0);
    std::ifstream in(p.saved.substr(9),std::ios::binary);
    std::ostringstream result; result<<in.rdbuf(); CHECK(result.str()==p.data);
    p.data.clear(); host.enumerate_skill_stats=nullptr;
    p.begin(0); p.tick(p.next); CHECK(p.matched==1 && p.skillRows.empty());
    ++areaId; p.tick(p.next); CHECK(!p.running && p.state=="Area changed");
    p.data.clear(); p.scan(); p.begin(0); p.tick(p.start+std::chrono::seconds(46)); CHECK(!p.running);
    std::cout<<"PASS - synthetic SDK, raw effects, target loss, stat changes, skill sets, TSV, area change, timeout\n";
    host.components.read_targetable=[](uintptr_t addr,TargetableAbi* a){
        a->valid=1;a->is_targetable=addr>=471;a->is_targeted_by_player=addr==472 && !phase;
        return 1;
    };
    static int refreshes=0;
    host.components.read_render=[](uintptr_t,RenderAbi* r){
        ++refreshes;r->valid=1;r->world_x=phase?2000.f:512.f;r->world_y=500;return 1;
    };
    host.entities.enumerate=[](PsdkEntityVisitorFn cb,void* u){
        ComponentAddressesAbi c{}; c.stats=2; c.buffs=3;
        for(int i=468;i<=475;++i){
            EntityInfoAbi e{};e.entity_type=PSDK_ENTITY_TYPE_MONSTER;e.id=i;e.is_valid=1;
            e.hp_current=e.hp_max=17058; e.world_x=500;e.world_y=500;
            c.targetable=i;c.life=100;c.render=200;
            if(i==469)e.world_x+=12;
            if(i>=473)e.grid_x=80;
            if(phase && i==468)continue;
            if(phase && i==470)e.hp_current=100;
            if(i==473)e.is_sleeping=1;
            if(i==474)e.entity_state=PSDK_ENTITY_STATE_MONSTER_FRIENDLY;
            if(i==475)e.world_x=-20;
            cb(&e,&c,u);
        }
    };
    host.render.world_to_screen=[](float x,float y,float,float* sx,float* sy){*sx=x;*sy=y;return 1;};
    {
        static int stage=0;
        HostAbi mock=host;
        mock.entities.enumerate=[](PsdkEntityVisitorFn cb,void* u){
            if(stage==1)return;
            for(int i=0;i<3;++i) {
                ComponentAddressesAbi c{};c.life=50;c.render=70+i;
                EntityInfoAbi e{};e.entity_type=PSDK_ENTITY_TYPE_MONSTER;e.id=100+stage*10+i;
                e.hp_current=1100;e.hp_max=2000;e.is_valid=1;e.rarity=i==2?2:3;e.grid_x=i*15.f;
                cb(&e,&c,u);
            }
        };
        mock.ui_find_elements=[](uintptr_t,const char*,int,int,int,uintptr_t* out,int){
            if(stage==1)return 0;
            *out=71;return 1;
        };
        mock.ui.get_text=[](uintptr_t,char* buf,size_t n)->size_t{
            if(buf && n>=6)strcpy_s(buf,n,"BOSS1");
            return 6;
        };
        mock.ui.compute_screen_rect=[](uintptr_t,float* x,float* y,float* w,float* h){
            *x=400;*y=10;*w=stage?350.f:600.f;*h=22;return 1;
        };
        Probe fight;PluginSDK_AttachHost(&fight,&mock,".");
        fight.area=areaId;fight.begin(0,true);
        CHECK(fight.running && fight.bossRun && fight.roster.size()==2 && fight.uiCount==1);
        CHECK(fight.uiData.find("BOSS1\t1\t400\t10\t600\t22")!=std::string::npos);
        stage=1;
        for(int i=0;i<5;++i)fight.tick(fight.next);
        CHECK(fight.running && fight.uiData.find("no_match")!=std::string::npos);
        stage=2;fight.tick(fight.next);
        CHECK(fight.roster.size()==4 && fight.roster.contains(121) && !fight.candidate);
        CHECK(fight.data.find("1200\t0\t121\t1")!=std::string::npos);
        CHECK(fight.uiData.find("1200\t")!=std::string::npos && fight.uiData.find("\t350\t22")!=std::string::npos);
        fight.tick(fight.start+std::chrono::seconds(90));CHECK(!fight.running && !watched);
        fight.save();CHECK(fight.saved.find(" and BossUI-")!=std::string::npos);
        std::cout<<"PASS - native bar samples, simultaneous uniques, phase gap, new IDs and paired save\n";
    }
    auto ig=ImGui::CreateContext();
    auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.DisplaySize={1920,1080};
    unsigned char* pixels=nullptr; int w,h;
    io.Fonts->GetTexDataAsRGBA32(&pixels,&w,&h);
    host.imgui_context=ig;
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    if(argc>1) {
        CHECK(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,
              D3D11_SDK_VERSION,&device,nullptr,nullptr)));
        host.d3d_device=device.Get();
    }
    Probe b;
    PluginSDK_AttachHost(&b,&host,argc>1?argv[1]:".");
    b.overlay.opt.enabled=true;
    reads=0;
    ImGui::NewFrame();
    {
        bars::Overlay test;
        test.opt.debuffsOnly=true; test.opt.icons=false; test.opt.ids=true;
        Entity enemy{}; enemy.Rarity=2;enemy.CurrentHP=500;enemy.MaxHP=1000;
        enemy.CurrentES=enemy.MaxES=100;
        bars::Status st;st.decay=1000;st.tracker=true;
        auto dl=ImGui::GetBackgroundDrawList();
        auto render=[&]{test.paint(dl,enemy,st,400,400,1,true);};
        int start=dl->VtxBuffer.Size;
        render();CHECK(dl->VtxBuffer.Size==start && !test.opt.needDecay());
        st.icons={{"soulrend",1,1,0},{"withered",4,5,1}};
        test.opt.limit=1;test.opt.effects={2,{}};
        render();CHECK(dl->VtxBuffer.Size==start);
        test.opt.effects.toggle("withered");
        render();CHECK(dl->VtxBuffer.Size>start);
        st.icons.erase(st.icons.begin());test.opt.effects={};test.opt.limit=5;
        float y=dl->VtxBuffer[start].pos.y;
        for(int offset:{-30,55}) {
            test.opt.debuffOffset=offset;
            int next=dl->VtxBuffer.Size;
            render();CHECK(std::abs(dl->VtxBuffer[next].pos.y-y+offset)<.01f);
        }
        st.icons.push_back({"contagion",1,3,3});
        test.opt.iconSize=32;test.opt.iconGap=7;
        int iconsStart=dl->VtxBuffer.Size;render();
        auto verts=dl->VtxBuffer.Data+iconsStart;
        CHECK(verts[1].pos.x-verts[0].pos.x==34);
        bool second=false;
        for(int j=iconsStart+4;j<dl->VtxBuffer.Size;++j) {
            auto& v=dl->VtxBuffer[j];
            if(v.col==verts[0].col && v.pos.x==verts[0].pos.x+39 && v.pos.y==verts[0].pos.y)second=true;
        }
        CHECK(second);
        test.opt.debuffsOnly=false;
        CHECK(test.opt.ids && test.opt.needDecay() && !test.opt.showIcons());
        std::cout<<"PASS - debuffs only, empty row, offsets and full mode restoration\n";
    }
    {
        bars::Overlay test;
        test.opt.marker=true;test.opt.coverage=false;test.opt.damagePerPoint=10;
        test.opt.decay=false;test.profiles.cull=true;
        Entity enemy{};enemy.Rarity=2;enemy.CurrentHP=15000;enemy.MaxHP=20000;
        bars::Status st;st.decay=800;
        auto dl=ImGui::GetBackgroundDrawList();
        constexpr auto purple=IM_COL32(194,126,255,255),bright=IM_COL32(243,192,255,255);
        constexpr auto track=IM_COL32(45,24,64,255);
        int start=0;
        auto render=[&]{
            start=dl->VtxBuffer.Size;
            test.paint(dl,enemy,st,400,400,1,false);
        };
        auto firstX=[&](ImU32 color){
            for(int j=start;j<dl->VtxBuffer.Size;++j)
                if(dl->VtxBuffer[j].col==color)return dl->VtxBuffer[j].pos.x;
            return -1.f;
        };
        render();CHECK(firstX(purple)==389 && firstX(track)<0);
        enemy.CurrentHP=8000;render();CHECK(firstX(bright)==389 && firstX(track)<0);
        st.decay=-1;render();CHECK(firstX(purple)<0 && firstX(bright)<0);
        st.decay=800;test.opt.marker=false;render();CHECK(firstX(track)==350);
        test.opt.bar=false;render();CHECK(firstX(track)<0 && firstX(purple)<0 && firstX(bright)<0);
        auto tmp=std::filesystem::temp_directory_path()/("AHB-settings-"+std::to_string(GetCurrentProcessId()));
        CHECK(std::filesystem::create_directory(tmp));
        test.opt.bar=true;test.opt.marker=true;test.opt.autoReserve=false;test.opt.reservedPct=66.25f;
        test.opt.effects={2,{"withered","curse_chaos_weakness"}};
        test.opt.panels={false,true,false,true,false,true};
        test.opt.iconSize=36;test.opt.iconGap=0;test.opt.showDps=false;test.opt.right=400;test.opt.dpsSeconds=7;test.opt.dpsTenths=9;test.opt.dpsIdleSeconds=3;test.settings(tmp,true);
        bars::Overlay restored;restored.settings(tmp,false);
        CHECK(!restored.opt.autoReserve && restored.opt.reservedPct==66.25f);
        CHECK(restored.opt.panels==test.opt.panels);
        CHECK(restored.opt.effects.mode==2 && restored.opt.effects.exceptions==test.opt.effects.exceptions);
        CHECK(restored.opt.effects.allows("withered",false) && !restored.opt.effects.allows("soulrend",false));
        CHECK(restored.opt.dpsSeconds==7 && restored.opt.dpsTenths==9 && restored.opt.dpsIdleSeconds==3);
        CHECK(restored.opt.iconSize==36 && restored.opt.iconGap==0 && !restored.opt.showDps && restored.opt.right==400);
        CHECK(restored.opt.bar && restored.opt.marker && !restored.opt.coverage && restored.profiles.cull);
        auto path=tmp/"bars.ini";
        std::ifstream input(path,std::ios::binary);
        std::string saved((std::istreambuf_iterator<char>(input)),{});input.close();
        auto window=saved.rfind(" 7");CHECK(window!=std::string::npos);
        std::filesystem::resize_file(path,window+4);
        restored.settings(tmp,false);
        CHECK(restored.opt.panels==bars::PanelOptions{});
        CHECK(restored.opt.effects.mode==0 && restored.opt.effects.exceptions.empty());
        CHECK(restored.opt.dpsTenths==9 && restored.opt.dpsIdleSeconds==5);
        std::filesystem::resize_file(path,window+2);
        restored.settings(tmp,false);
        CHECK(restored.opt.dpsSeconds==7 && restored.opt.dpsTenths==2);
        std::filesystem::resize_file(path,window);
        restored.settings(tmp,false);
        CHECK(restored.opt.dpsSeconds==1 && restored.opt.right==400 && !restored.opt.showDps);
        auto end=saved.find("DecayMarker");CHECK(end!=std::string::npos);
        std::filesystem::resize_file(path,end);
        restored.settings(tmp,false);
        CHECK(restored.opt.bar && !restored.opt.marker && restored.profiles.cull);
        std::filesystem::remove(path);std::filesystem::remove(tmp);
        std::cout<<"PASS - 40% Decay threshold, coverage, missing values, separate bar, off and settings migration\n";
    }
    b.DrawUI();
    CHECK(b.overlay.visible==1 && b.overlay.overlaps==4);
    CHECK(reads==1 && b.overlay.cache.size()==1 && b.overlay.cache.contains(472));
    CHECK(b.overlay.cache.at(472).anim.y==350);
    CHECK(refreshes==1 && b.overlay.cache.at(472).motion.x==512);
    Probe g;
    PluginSDK_AttachHost(&g,&host,".");
    g.area=areaId;g.groupMode=true;g.begin(468);g.tick(g.start);
    CHECK(g.roster.size()==5 && g.count==1 && g.candidate==472 && !watched);
    CHECK(g.data.find("0\t468\t472\t1\t1\t1\t")!=std::string::npos);
    phase=1;g.tick(g.next);
    CHECK(g.candidate==471 && g.data.find("100\t468\t468\t0\n")!=std::string::npos);
    b.DrawUI();
    CHECK(b.overlay.visible==2 && b.overlay.overlaps==2 && b.overlay.cache.contains(470));
    CHECK(b.overlay.cache.at(470).motion.x==500);
    ++areaId;g.tick(g.next);CHECK(!g.running && !watched);
    phase=0;
    std::cout<<"PASS - preferred ID, one buff read, split, anchor loss and area reset\n";
    b.overlay.opt.merge=false;
    b.DrawUI();
    CHECK(b.overlay.visible==5);
    CHECK(!b.overlay.meter.previous.groups.empty());
    b.overlay.opt.showDps=false;b.DrawUI();b.DrawUI();
    CHECK(b.overlay.meter.losses.empty() && b.overlay.meter.previous.groups.empty() && b.overlay.meter.last==Clock::time_point{});
    b.overlay.opt.showDps=true;b.DrawUI();
    CHECK(b.overlay.meter.dps(1)==0);
    auto signalled=[](){
        wchar_t name[96];
        swprintf_s(name,L"Local\\Tenneteu.AHB.HidePanels.v1.%lu",GetCurrentProcessId());
        HANDLE h=OpenEventW(SYNCHRONIZE,FALSE,name);
        if(!h)return false;
        CloseHandle(h);return true;
    };
    CHECK(!signalled());
    auto checkSkills=[&](int state){
        skills=state;
        for(int i=0;i<3;++i){b.overlay.panelFilter.next={};b.DrawUI();}
        return signalled() && !b.overlay.visible && !b.overlay.meter.previous.groups.empty();
    };
    CHECK(checkSkills(1));CHECK(checkSkills(2));CHECK(checkSkills(4));
    CHECK(!checkSkills(3) && !signalled());CHECK(!checkSkills(5) && !signalled());
    b.overlay.opt.panels.atlas=false;CHECK(!checkSkills(1) && !signalled());
    b.overlay.opt.panels.atlas=true;CHECK(checkSkills(1));
    CHECK(!checkSkills(0) && !signalled() && b.overlay.visible==5);
    std::cout<<"PASS - Atlas Skills heading, panel signal, HUD exclusions, settings and close\n";
    treeOpen=true;b.overlay.meter.clear();b.DrawUI();CHECK(signalled());
    CHECK(!b.overlay.visible && b.overlay.cache.empty() && !b.overlay.meter.previous.groups.empty());
    gamePaused=true;b.DrawUI();CHECK(b.overlay.meter.paused);
    b.overlay.opt.panels.tree=false;b.DrawUI();CHECK(b.overlay.visible==5 && !signalled());
    treeOpen=gamePaused=false;b.DrawUI();CHECK(!b.overlay.meter.paused);
    std::cout<<"PASS - panel visibility and paused DPS clock\n";
    std::cout<<"PASS - DPS tracking stops when disabled and resumes fresh\n";
    ImGui::Begin("Settings");b.DrawSettings();ImGui::End();
    ImGui::Render();CHECK(ImGui::GetDrawData()->TotalVtxCount>0);
    std::cout<<"PASS - ImGui, overlap grouping, separate IDs and filtering\n";
    for(int i=0;i<7;++i) {
        for(int pass=0;pass<3;++pass) {
            io.AddMousePosEvent(90.f+165.f*i,96);
            if(pass)io.AddMouseButtonEvent(0,pass==1);
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({1180,800});
            ImGui::Begin("Groups",nullptr,ImGuiWindowFlags_NoTitleBar);
            b.DrawSettings();ImGui::End();ImGui::Render();
        }
        CHECK(b.overlay.tab==i);
    }
    std::cout<<"PASS - ImGui clicks select all seven animated previews\n";
    {
        bars::Overlay test;
        test.opt.debuffsOnly=true;test.opt.debuffOffset=180;
        test.overlayHeight=1440;
        auto& rare=test.profiles.groups[2];
        rare.hp=IM_COL32(123,44,171,255);
        for(int pass=0;pass<3;++pass) {
            rare.height=pass?20:7;rare.width=pass?200:100;
            test.profiles.scaleResolution=pass!=2;
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({1180,800});
            ImGui::Begin("Preview geometry",nullptr,ImGuiWindowFlags_NoTitleBar);
            auto dl=ImGui::GetWindowDrawList();
            int start=dl->VtxBuffer.Size;
            test.preview();
            bool found=false;
            int bars=0,badges=0,icons=0;
            for(int j=start;j<dl->VtxBuffer.Size;++j) {
                auto color=dl->VtxBuffer[j].col;
                if(color==IM_COL32(45,24,64,255))++bars;
                if(color==IM_COL32(38,15,55,250))++badges;
                if(color==IM_COL32(169,146,115,245))++icons;
            }
            CHECK(bars==16 && badges>0 && icons>0);
            for(int j=start;j+3<dl->VtxBuffer.Size;++j) {
                auto v=dl->VtxBuffer.Data+j;
                if(v[0].col!=rare.hp || v[1].col!=rare.hp)continue;
                CHECK(v[2].pos.y-v[0].pos.y==(pass==0?9:pass==1?27:20));
                int bg=j-1;
                while(bg>=start && dl->VtxBuffer[bg].col!=IM_COL32(44,23,31,255))--bg;
                CHECK(bg>=start+3);
                bg-=3;
                CHECK(dl->VtxBuffer[bg].pos.x==v[0].pos.x && dl->VtxBuffer[bg].pos.y==v[0].pos.y);
                CHECK(dl->VtxBuffer[bg+1].pos.x-dl->VtxBuffer[bg].pos.x==(pass==0?133:pass==1?267:200));
                for(auto& cmd:dl->CmdBuffer) {
                    if(!cmd.ElemCount || dl->IdxBuffer[cmd.IdxOffset]>j ||
                        dl->IdxBuffer[cmd.IdxOffset+cmd.ElemCount-1]<j)continue;
                    CHECK(dl->VtxBuffer[bg].pos.x>=cmd.ClipRect.x && v[0].pos.y>=cmd.ClipRect.y);
                    CHECK(dl->VtxBuffer[bg+1].pos.x<=cmd.ClipRect.z && v[2].pos.y<=cmd.ClipRect.w);
                    found=true;
                }
            }
            CHECK(found && test.opt.debuffsOnly && test.opt.debuffOffset==180);
            ImGui::End();ImGui::Render();
        }
        std::cout<<"PASS - visible rare preview at 133x9, 267x27 and 200x20 with debuffs only and offset 180\n";
    }
    {
        // The line sits above the DPS number and shows its tooltip only under the pointer.
        auto tmp=std::filesystem::temp_directory_path()/("AHB-ttk-"+std::to_string(GetCurrentProcessId()));
        CHECK(std::filesystem::create_directory(tmp));
        bars::Overlay o;
        auto& kill=o.killTimer.last[3];
        kill.order=1;kill.seconds=83.4;kill.rarity=3;kill.area="Crypt";kill.path=L"Metadata/Monsters/Test/BossMap@79";
        auto run=[&](ImVec2 mouse){
            io.AddMousePosEvent(mouse.x,mouse.y);
            ImGui::NewFrame();
            o.drawTtk(ImGui::GetMainViewport(),{});
            int vertices=ImGui::GetForegroundDrawList()->VtxBuffer.Size;
            ImGui::Render();
            return vertices;
        };
        CHECK(run({5,5})==0);
        auto r=o.ttkRect;CHECK(r.z>r.x && r.w>r.y && r.w<io.DisplaySize.y-176*.75f);
        ImVec2 centre{(r.x+r.z)/2,(r.y+r.w)/2};
        CHECK(run(centre)>0);
        o.opt.ttkRarities=7;CHECK(run(centre)==0);o.opt.ttkRarities=8;
        o.opt.bottom=1440;CHECK(run({5,5})==0 && o.ttkRect.y>0);o.opt.bottom=176;
        o.killTimer.fresh={kill,kill};o.killTimer.fresh[1].rarity=0;
        o.logKills(tmp);o.logKills(tmp);
        std::ifstream log(tmp/"ttk.log");std::string line,row;int lines=0;
        while(std::getline(log,row)){++lines;line=row;}
        log.close();
        CHECK(lines==3 && line.find("\t83.40\t0.00\t3\tMetadata/Monsters/Test/BossMap\tCrypt\t")!=std::string::npos);
        {
            CHECK(!std::filesystem::exists(tmp/"ttk_life.log"));
            auto read=[&](const char* name){std::ifstream in(tmp/name,std::ios::binary);return std::string((std::istreambuf_iterator<char>(in)),{});};
            o.killTimer.fresh={kill};o.killTimer.fresh[0].id=603;
            o.killTimer.fresh[0].curve={{0,900,50,false},{.1,800,0,true}};
            o.logKills(tmp);
            auto text=read("ttk_life.log");
            CHECK(text.starts_with("time\tid\tfight_s") && text.find("\t603\t0.000\t900\t50\t0")!=std::string::npos && text.find("\t603\t0.100\t800\t0\t1")!=std::string::npos);
            auto kills=read("ttk.log");
            CHECK(kills.find(text.substr(text.find('\n')+1,19))!=std::string::npos);
            CHECK(!std::filesystem::exists(tmp/"ttk_state.log")); // Nothing was read.
            auto& h=o.killTimer.fresh[0].history;
            h.update(0,{{{'b',"curse"},{1,2,5}},{{'s',"302"},{-52}}});
            h.update(.2,{{{'s',"302"},{0}}});
            h.reads=2;h.spent=.5;h.slowest=.4;
            o.logKills(tmp);
            auto state=read("ttk_state.log");
            CHECK(state.starts_with("time\tid\tfight_s\tkind") && state.find("\t603\t0.000\tbuff\tcurse\tnew\t1\t2\t5.000")!=std::string::npos);
            CHECK(state.find("\t603\t0.000\tstat\t302\tnew\t-52\t")!=std::string::npos && state.find("\t0.200\tstat\t302\tchanged\t0\t")!=std::string::npos);
            CHECK(state.find("\t0.200\tbuff\tcurse\tgone\t")!=std::string::npos && state.find("\tcost\taverage_ms\t\t0.250\t")!=std::string::npos);
            h={};std::filesystem::remove(tmp/"ttk_state.log");
            std::filesystem::remove(tmp/"ttk_life.log");o.logKills(tmp);
            std::filesystem::resize_file(tmp/"ttk_life.log",5000001);
            o.logKills(tmp);
            CHECK(std::filesystem::file_size(tmp/"ttk_life.old.log")==5000001 && read("ttk_life.log")==text);
            std::filesystem::remove(tmp/"ttk_life.log");std::filesystem::remove(tmp/"ttk_life.old.log");
        }
        o.opt.showTtk=false;o.opt.ttkRarities=5;o.settings(tmp,true);
        bars::Overlay restored;restored.settings(tmp,false);
        CHECK(!restored.opt.showTtk && restored.opt.ttkRarities==5);
        std::filesystem::remove(tmp/"ttk.log");std::filesystem::remove(tmp/"bars.ini");std::filesystem::remove(tmp);
        std::cout<<"PASS - time to kill line, tooltip, log and settings\n";
    }
    {
        // Reading a boss through the plugin interface. Without any stats the read counts as failed.
        static bool empty=false;
        HostAbi mock=host;
        mock.components.enumerate_stats=[](uintptr_t addr,PsdkStatVisitorFn cb,void* u){
            if(empty || addr!=70)return;
            cb(302,-52,PSDK_STAT_SOURCE_ITEMS,u);cb(302,7,PSDK_STAT_SOURCE_BUFFS,u);
        };
        mock.enumerate_buffs_aggregated=[](uintptr_t addr,PsdkBuffVisitorFn cb,void* u){
            BuffAbi b{};b.name_addr=2;b.charges=3;b.effectiveness=4;b.time_left=5;if(addr==71)cb(&b,u);
        };
        PluginSDK::Context ctx{};ctx.Components.Init(&mock.components,&mock);
        Entity e{};bars::KillTimer::State s;
        CHECK(!bars::Overlay::readState(&ctx,e,s));
        e.Components.Stats=70;e.Components.Buffs=71;
        CHECK(bars::Overlay::readState(&ctx,e,s) && s.size()==3);
        CHECK((s[{'s',"302"}].value==-52 && s[{'t',"302"}].value==7 && s[{'b',"Decay"}].value==3 && s[{'b',"Decay"}].effect==4));
        s.clear();empty=true;CHECK(!bars::Overlay::readState(&ctx,e,s));
        std::cout<<"PASS - boss buffs and stats through the plugin interface\n";
    }
    {
        // Delirium helpers never get a bar. A normal monster at the same spot always keeps its own.
        static float gap=0;
        static bool helper=true;
        HostAbi mock=host;
        mock.entities.enumerate=[](PsdkEntityVisitorFn cb,void* u){
            for(int i=0;i<2;++i) {
                ComponentAddressesAbi c{};c.life=50+i;c.render=0;
                EntityInfoAbi e{};e.entity_type=PSDK_ENTITY_TYPE_MONSTER;e.id=900+i;e.is_valid=1;
                e.hp_max=i?5000:900000;e.hp_current=i?5000:200000;e.rarity=i?0:3;e.path_addr=i && helper?903:904;
                e.world_x=500+(i?gap:0);e.world_y=500;
                cb(&e,&c,u);
            }
        };
        mock.memory.read_wstring=[](uintptr_t addr,wchar_t* out,size_t n)->size_t{
            const wchar_t* s=addr==903?L"Metadata/Monsters/LeagueDelirium/DeliriumDemonUniquePhysicalPizzaSlam@79":L"Metadata/Monsters/Other@79";
            if(out && n>wcslen(s))wcscpy_s(out,n,s);
            return wcslen(s)+1;
        };
        Probe a;PluginSDK_AttachHost(&a,&mock,".");
        a.overlay.opt.enabled=true;
        auto shown=[&](float distance){
            gap=distance;ImGui::NewFrame();a.DrawUI();ImGui::Render();return a.overlay.visible;
        };
        CHECK(shown(0)==1);CHECK(shown(40)==1);
        a.overlay.opt.merge=false;CHECK(shown(0)==1);
        helper=false;CHECK(shown(0)==2);a.overlay.opt.merge=true;CHECK(shown(0)==2);CHECK(shown(40)==2);
        auto is=[](const wchar_t* path){Entity e{};e.Path=std::wstring(L"Metadata/Monsters/LeagueDelirium/")+path;return bars::deliriumHelper(e);};
        CHECK(is(L"DeliriumDemonFireSword_@80") && is(L"DeliriumDemonPhysicalPizzaSlam___") && is(L"DeliriumSkillDaemonMonsterSlamma__@80"));
        CHECK(!is(L"DeliriumDemonBossFinalWild@80") && !is(L"DeliriumDemonBossPhysical") && !is(L"DeliriumMinion1") && !is(L"Minions/DeliriumEliteFury"));
        std::cout<<"PASS - Delirium helpers without bars, normal monsters at the same spot and real Delirium enemies with bars\n";
    }
    if(argc>1) {
        auto& atlas=b.overlay.atlas;
        // POEFixer may reorder cells when it updates the local icon catalog.
        CHECK(atlas.view && atlas.cells.contains("soulrend") && atlas.cells.contains("withered"));
        CHECK(atlas.cells.at("soulrend")!=atlas.cells.at("withered"));
        CHECK(!atlas.buffs.empty() && atlas.rows.size()>atlas.buffs.size());
        CHECK(!b.overlay.opt.effects.allows(*atlas.buffs.begin(),true));
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({920,650});ImGui::Begin("Effects test");
        strcpy_s(b.overlay.effectSearch,"TEMPORAL_CHAINS");
        b.overlay.effectMenu();
        CHECK(!b.overlay.matches.empty());
        ImGui::End();ImGui::Render();
        bool texture=false;
        for(auto* list:ImGui::GetDrawData()->CmdLists)
            for(auto& cmd:list->CmdBuffer)if(cmd.GetTexID()==(ImTextureID)(uintptr_t)atlas.view.Get())texture=true;
        CHECK(texture);
        std::cout<<"PASS - searchable effect checklist and local icon texture via D3D11 WARP\n";
        for(int file=2;file<argc;++file) {
            std::ifstream src(argv[file]); CHECK(src);
            std::string line,ms;
            std::vector<Buff> buffs;
            Entity e{};int raw=-1,frames=0,peak=-1,maxWither=0;
            bool drained=false;
            auto emit=[&]{
                if(ms.empty())return;
                bars::Status st;
                bars::aggregate(st,buffs,atlas);
                if(st.tracker)st.decay=raw;
                for(auto& icon:st.icons) {
                    if(icon.name=="withered")maxWither=std::max(maxWither,icon.count);
                    if(icon.name=="soulrend" && st.decay==0 && peak>0)drained=true;
                }
                peak=std::max(peak,st.decay);
                ImGui::NewFrame();
                b.overlay.paint(ImGui::GetBackgroundDrawList(),e,st,500,450,1,true);
                ImGui::Render();
                ++frames;
                buffs.clear();raw=-1;
            };
            std::getline(src,line);
            while(std::getline(src,line)){
                std::istringstream row(line);
                std::string v[14]; for(auto& t:v)std::getline(row,t,'\t');
                if(v[0]!=ms){emit();ms=v[0];}
                e.Id=std::stoul(v[1]);e.CurrentHP=std::stoi(v[2]);e.MaxHP=std::max(e.CurrentHP,e.MaxHP);
                if(v[4]=="effect"){
                    Buff eff;eff.Name=v[5];eff.Charges=short(std::stoi(v[9]));eff.TimeLeft=std::stof(v[11]);
                    buffs.push_back(eff);
                }
                if(v[4]=="enemy" && v[5]=="0" && v[7]==std::to_string(bars::decayKey))raw=std::stoi(v[8]);
            }
            emit();
            CHECK(frames>0);
            if(e.Id==395 || e.Id==470) {CHECK(maxWither==6);}
            if(e.Id==473) {CHECK(frames==397 && peak==4220 && maxWither==5);}
            if(e.Id==494) {CHECK(frames==591 && peak==4515 && maxWither==3);}
            if(e.Id==395) {CHECK(peak==5304 && frames==109);}
            if(e.Id==470) {CHECK(peak==227 && drained && frames==83);}
            std::cout<<"PASS - replay target "<<e.Id<<" frames "<<frames<<" peak "<<peak
                     <<" drained "<<drained<<" max Wither "<<maxWither<<"\n";
        }
    }
    b.OnDisable();
    ImGui::DestroyContext(ig);
}
