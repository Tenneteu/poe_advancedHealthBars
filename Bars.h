#pragma once
#include <iomanip>
#include <shlwapi.h>
#pragma comment(lib,"shlwapi.lib")
#include <deque>
#include <utility>
#include <d3d11.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <tuple>
#include <string_view>
#pragma comment(lib,"windowsapp.lib")
#pragma comment(lib,"windowscodecs.lib")
#pragma comment(lib,"ole32.lib")

namespace bars {
using Microsoft::WRL::ComPtr;
using namespace PluginSDK;
using namespace std::chrono_literals;
namespace fs=std::filesystem;
constexpr int decayKey=27463;
struct EffectFilter {
    int mode=0; // 0 debuffs by default, 1 all, 2 none
    std::unordered_set<std::string> exceptions;
    bool allows(const std::string& id,bool buff) const {
        return (mode==1 || (!mode && !buff)) != (!exceptions.empty() && exceptions.contains(id));
    }
    void toggle(const std::string& id) {
        if(!exceptions.erase(id))exceptions.insert(id);
    }
    void save(std::ostream& out) const {
        out<<"\nEffects "<<mode<<' '<<exceptions.size();
        for(auto& id:exceptions)out<<' '<<std::quoted(id);
    }
    void load(std::istream& in) {
        std::string key,id;int m,count;
        EffectFilter tmp;
        if(!(in>>key>>m>>count) || key!="Effects" || m<0 || m>2 || count<0 || count>16000)return;
        tmp.mode=m;
        while(count-->0) {
            if(!(in>>std::quoted(id)) || id.empty() || id.size()>512)return;
            tmp.exceptions.insert(id);
        }
        *this=std::move(tmp);
    }
};
inline int rankOf(const std::string& n);
struct Atlas {
    struct Entry { std::string id,name; int cell; bool buff; };
    std::vector<Entry> rows;
    std::unordered_set<std::string> buffs;
    ID3D11Device* attempted=nullptr;
    ComPtr<ID3D11ShaderResourceView> view;
    std::unordered_map<std::string,int> cells;
    unsigned w=0,h=0;
    void load(void* raw,fs::path dir) {
        auto device=static_cast<ID3D11Device*>(raw);
        if(!device || attempted==device) return;
        attempted=device; view.Reset(); cells.clear();rows.clear();buffs.clear();
        struct Apartment {
            HRESULT hr=RoInitialize(RO_INIT_MULTITHREADED);
            // Cached factories die with the apartment, and a second load would crash on them.
            ~Apartment(){if(SUCCEEDED(hr)){winrt::clear_factory_cache();RoUninitialize();}}
        } apartment;
        try {
            if(!dir.has_filename())dir=dir.parent_path();
            dir=dir.parent_path().parent_path()/"Resources"/"buffs";
            std::ifstream input(dir/"catalog.json",std::ios::binary);
            if(!input || fs::file_size(dir/"catalog.json")>16000000) return;
            std::string json((std::istreambuf_iterator<char>(input)),{});
            auto catalog=winrt::Windows::Data::Json::JsonObject::Parse(winrt::to_hstring(json));
            auto info=catalog.GetNamedObject(L"atlas");
            ComPtr<IWICImagingFactory> factory;
            ComPtr<IWICBitmapDecoder> decoder;
            ComPtr<IWICBitmapFrameDecode> frame;
            ComPtr<IWICFormatConverter> convert;
            if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) ||
               FAILED(factory->CreateDecoderFromFilename((dir/L"buffs.png").c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnLoad,&decoder)) ||
               FAILED(decoder->GetFrame(0,&frame)) || FAILED(frame->GetSize(&w,&h)) ||
               !w || !h || w>4096 || h>4096 || w%64 || h%64 ||
               w!=info.GetNamedNumber(L"width") || h!=info.GetNamedNumber(L"height") ||
               FAILED(factory->CreateFormatConverter(&convert)) ||
               FAILED(convert->Initialize(frame.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))) return;
            std::vector<BYTE> pixels(w*h*4);
            if(FAILED(convert->CopyPixels(nullptr,w*4,UINT(pixels.size()),pixels.data()))) return;
            for(auto item:catalog.GetNamedArray(L"entries")) {
                auto obj=item.GetObject();
                auto cell=obj.GetNamedNumber(L"cell",-1);
                auto type=obj.GetNamedString(L"tab",L"");
                if(type!=L"debuff" && type!=L"buff")continue;
                auto id=winrt::to_string(obj.GetNamedString(L"id"));
                if(id=="decay_tracker" || id=="decay_gain" || id.empty())continue;
                if((cell<0 || cell>=w*h/4096) && rankOf(id)==5)continue;
                int index=cell>=0 && cell<w*h/4096?int(cell):-1;
                if(index>=0 && !cells.emplace(id,index).second)continue;
                auto name=obj.HasKey(L"names")?winrt::to_string(obj.GetNamedObject(L"names").GetNamedString(L"en",L"")):"";
                if(type==L"buff")buffs.insert(id);
                rows.push_back({id,name.empty()?id:name,index,type==L"buff"});
            }
            std::sort(rows.begin(),rows.end(),[](auto& a,auto& b){
                return std::tie(a.name,a.id)<std::tie(b.name,b.id);
            });
            if(rows.empty())return;
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width=w; desc.Height=h; desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
            desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM; desc.Usage=D3D11_USAGE_IMMUTABLE;
            desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA init{pixels.data(),w*4,0};
            ComPtr<ID3D11Texture2D> texture;
            if(SUCCEEDED(device->CreateTexture2D(&desc,&init,&texture)))
                device->CreateShaderResourceView(texture.Get(),nullptr,&view);
        } catch(...) {view.Reset();}
    }
};
struct Effect {
    std::string name;
    int count=0;
    float seconds=0;
    int rank=0;
};
// Predict only between repeated screen samples, including camera motion.
// Never feed a predicted position back into the next velocity measurement.
struct Motion {
    Clock::time_point changed{};
    float x=0,y=0,vx=0,vy=0,interval=0;
    bool ready=false;
    void update(float& sx,float& sy,Clock::time_point now) {
        float dt=std::chrono::duration<float>(now-changed).count();
        float dx=sx-x,dy=sy-y;
        if(!ready || dt>=.14f || dt<0 || std::hypot(dx,dy)>120.f) {
            ready=true;changed=now;x=sx;y=sy;interval=0;return;
        }
        if(dx!=0 || dy!=0) {
            interval=0;
            if(dt>=.004f && std::hypot(dx,dy)<=dt*2800.f) {
                vx=dx/dt;vy=dy/dt;interval=std::min(dt,.055f);
            }
            x=sx;y=sy;changed=now;return;
        }
        if(interval<=0 || dt>=interval*2)return;
        float lead=std::min({dt,2*interval-dt,40.f/std::max(1.f,std::hypot(vx,vy))});
        sx+=vx*lead;sy+=vy*lead;
    }
};
inline bool eligible(const Entity&);
inline constexpr const char* names[]={"Normal","Magic","Rare","Unique","Minions","Party","You"};
inline constexpr int defaults[]={30,20,10,5};
struct Style {
    bool enabled=true, damaged=false, life=true, shield=true, frame=true;
    static constexpr int anchor=150,legacyDefault=8;
    int width=100,height=7,segments=1,offset=0,text=0;
    float screenOffset(float scale) const { return (anchor+offset)*scale; }
    ImU32 hp=IM_COL32(225,57,45,255),es=IM_COL32(132,208,255,255),
          border=IM_COL32_WHITE,fg=IM_COL32(244,242,235,255);
    bool valid() const {
        return width>=30 && width<=300 && height>=2 && height<=32 && segments>=1 &&
            segments<=20 && offset>=-anchor && offset<=180 && text>=0 && text<=4;
    }
};
inline Style preset(int i) {
    constexpr int widths[]={60,76,100,128,48,88,104},heights[]={5,6,7,9,4,7,8};
    constexpr ImU32 colors[]={0xff484a61,0xfffd9f72,0xff65d9fb,0xff3783f6,0xff88c276,0xff78d556,0xff5140d6};
    Style g;
    g.width=widths[i];g.height=heights[i];g.enabled=i<4;
    g.text=i==2||i==3;g.border=colors[i];g.frame=i<4;
    if(i==4 || i==5)g.hp=IM_COL32(73,186,119,255);
    return g;
}
inline std::string utf8(const std::wstring& str) {
    return winrt::to_string(winrt::hstring(str));
}
inline std::string species(const Entity& e) {
    auto path=utf8(e.Path);
    auto at=path.rfind('@');
    if(at!=std::string::npos && path.find_first_not_of("0123456789",at+1)==std::string::npos)path.resize(at);
    return path;
}
inline std::wstring_view basePath(const Entity& e) {
    std::wstring_view path=e.Path;
    return path.substr(0,path.find(L'@'));
}
// Delirium ties unseen attackers, all called "Manifested Demon", to rare and unique enemies.
// They have their own life, so their bars would lie inside the bar of the enemy.
inline bool deliriumHelper(const Entity& e) {
    auto path=basePath(e);
    constexpr std::wstring_view demon=L"Metadata/Monsters/LeagueDelirium/DeliriumDemon";
    if(path.starts_with(demon))return !path.substr(demon.size()).starts_with(L"Boss"); // Omniphobia and Kosis are real.
    return path.starts_with(L"Metadata/Monsters/LeagueDelirium/DeliriumSkillDaemon");
}
struct Profiles {
    Style groups[7];
    bool town=false,hideout=false,scaleResolution=true,shadow=true,smooth=false,trail=true,
         fade=true,cull=false,autoHeight=true,mana=true;
    int smoothing=30,font=13,height=120,threshold[4]={30,20,10,5};
    ImU32 trailColor=IM_COL32(255,201,109,245),cullColor=IM_COL32_WHITE;
    std::set<std::string> hidden,party;
    Profiles(){for(int i=0;i<7;++i)groups[i]=preset(i);}
    int classify(const Entity& e,uint32_t self) const {
        if(!e.Id || !e.IsValid || e.IsSleeping || e.MaxHP<=0 || e.CurrentHP<=0)return -1;
        if(e.EntityType==EntityType::Player) {
            if(e.Id==self || e.EntitySubtype==EntitySubtype::PlayerSelf)return 6;
            return groups[5].enabled && !party.empty() && party.contains(utf8(e.PlayerName))?5:-1;
        }
        if(e.EntityType!=EntityType::Monster)return -1;
        if(e.EntityState==EntityState::MonsterFriendly)return 4;
        if(!eligible(e) || deliriumHelper(e) || (!hidden.empty() && hidden.contains(species(e))))return -1;
        return std::clamp(e.Rarity,0,3);
    }
    void save(std::ostream& out) const {
        out<<"\nAHB7 "<<town<<' '<<hideout<<' '<<scaleResolution<<' '<<shadow<<' '<<smooth<<' '<<trail
           <<' '<<fade<<' '<<cull<<' '<<autoHeight<<' '<<mana<<' '<<smoothing<<' '<<font<<' '<<height
           <<' '<<trailColor<<' '<<cullColor;
        for(int t:threshold)out<<' '<<t;
        for(auto& g:groups)out<<'\n'<<g.enabled<<' '<<g.damaged<<' '<<g.life<<' '<<g.shield<<' '<<g.frame
            <<' '<<g.width<<' '<<g.height<<' '<<g.segments<<' '<<g.offset<<' '<<g.text
            <<' '<<g.hp<<' '<<g.es<<' '<<g.border<<' '<<g.fg;
        for(auto set:{&hidden,&party}) {
            out<<'\n'<<set->size();
            for(auto& str:*set)out<<' '<<std::quoted(str);
        }
    }
    bool load(std::istream& in) {
        std::string tag;
        if(!(in>>tag) || (tag!="AHB6" && tag!="AHB7") || !(in>>town>>hideout>>scaleResolution>>shadow>>smooth>>trail
            >>fade>>cull>>autoHeight>>mana>>smoothing>>font>>height>>trailColor>>cullColor)
            || smoothing<1 || smoothing>200 || font<8 || font>28 || height<0 || height>400)return false;
        for(auto& t:threshold)if(!(in>>t)||t<0||t>100)return false;
        for(auto& g:groups)if(!(in>>g.enabled>>g.damaged>>g.life>>g.shield>>g.frame>>g.width>>g.height
            >>g.segments>>g.offset>>g.text>>g.hp>>g.es>>g.border>>g.fg)||!g.valid())return false;
        // Keep differences between groups when rebasing the old 8 px default.
        if(tag=="AHB6")for(auto& g:groups) {
            if(g.offset< -120)return false;
            g.offset-=Style::legacyDefault;
        }
        for(auto set:{&hidden,&party}) {
            int n;
            if(!(in>>n)||n<0||n>4096)return false;
            while(n-->0) {
                std::string str;
                if(!(in>>std::quoted(str)) || str.empty() || str.size()>4096)return false;
                set->insert(str);
            }
        }
        return true;
    }
};
struct Animation {
    float x=0,y=0,tail=0,alpha=0,mana=-1;
    int group=-1;
    bool started=false;
    void step(const Profiles& p,float tx,float ty,float hp,float dt) {
        float t=p.smooth && started && std::hypot(tx-x,ty-y)<160 ? 1-std::exp(-dt*1000/p.smoothing):1;
        x+=(tx-x)*t;y+=(ty-y)*t;
        tail=started && p.trail?std::max(hp,tail-dt*.42f):hp;
        alpha=p.fade?std::min(1.f,alpha+dt*10):1;
        started=true;
    }
};

struct Status {
    Animation anim;
    Entity last;
    Motion motion;
    int decay=-1;
    bool tracker=false;
    std::vector<Effect> icons;
    Clock::time_point sampled{};
    uint64_t seen=0;
};
inline int rankOf(const std::string& n) {
    if(n=="soulrend") return 0;
    if(n=="withered") return 1;
    if(n=="curse_chaos_weakness") return 2;
    if(n=="contagion") return 3;
    if(n=="hinder") return 4;
    return 5;
}
inline void aggregate(Status& s,const std::vector<Buff>& effects,const Atlas& atlas) {
    s.icons.clear(); s.tracker=false; s.decay=-1;
    for(auto& b:effects) {
        if(b.Name=="decay_tracker" || b.Name=="decay_gain"){s.tracker=true; continue;}
        int rank=rankOf(b.Name);
        if(rank==5 && !atlas.cells.contains(b.Name)) continue;
        auto it=std::find_if(s.icons.begin(),s.icons.end(),[&](auto& i){return i.name==b.Name;});
        if(it==s.icons.end()) {
            s.icons.push_back({b.Name,0,0,rank}); it=s.icons.end()-1;
        }
        it->count+=std::max(1,int(b.Charges));
        if(std::isfinite(b.TimeLeft)) it->seconds=std::max(it->seconds,b.TimeLeft);
    }
    std::sort(s.icons.begin(),s.icons.end(),[](auto& a,auto& b){
        return a.rank!=b.rank ? a.rank<b.rank : a.name<b.name;
    });
}
inline bool damageTarget(const Entity& e) {
    return e.IsValid && e.Id && e.EntityType==EntityType::Monster &&
        e.MaxHP>0 && !e.IsSleeping && e.EntityState!=EntityState::MonsterFriendly &&
        e.EntityState!=EntityState::PinnacleBossHidden && e.EntityState!=EntityState::Useless;
}
inline bool eligible(const Entity& e) {return e.CurrentHP>0 && damageTarget(e);}
// Compare snapshot values only. Never retain a host entity or component pointer.
inline auto groupKey(const Entity& e) {
    auto life=e.Components.Life,render=e.Components.Render;
    bool shared=life && render;
    return std::tuple{shared?life:uintptr_t{},shared?render:uintptr_t{},
        shared?0.f:e.WorldX,shared?0.f:e.WorldY,shared?0.f:e.WorldZ,
        shared?0.f:e.GridPositionX,shared?0.f:e.GridPositionY,
        e.CurrentHP,e.MaxHP,e.CurrentES,e.MaxES,e.Rarity,std::wstring_view(e.Path)};
}
inline auto priority(const Entity& e,const Targetable& a) {
    return std::tuple{a.Valid && a.IsTargetedByPlayer,a.Valid && a.IsTargetable,
                      a.Valid && a.IsHighlightable,e.Components.Buffs!=0,
                      e.Components.Stats!=0,UINT32_MAX-e.Id};
}
inline bool positioned(const Entity& e) {
    return std::isfinite(e.WorldX) && std::isfinite(e.WorldY) && std::isfinite(e.WorldZ) &&
           std::isfinite(e.GridPositionX) && std::isfinite(e.GridPositionY);
}
struct TargetHint {
    Targetable flags{};
    Clock::time_point deadline{};
    uint64_t seen=0;
};
// Measure only a continuous, positive pool during a single player-owned debuff.
// The debuff clock avoids counting menu time, paused frames and duplicate snapshots.
struct Meter {
    float start=0,last=0,span=0,rate=0,duration=0,total=0;
    int initial=0,previous=0,changes=0;
    void sample(int amount,const std::vector<Buff>& effects,uint32_t player) {
        const Buff* active=nullptr;
        bool gain=false;
        int instances=0;
        for(auto& b:effects) {
            if(b.Name=="decay_gain") gain=true;
            if(b.Name=="soulrend") {active=&b; ++instances;}
        }
        if(gain || amount<=0 || instances!=1 || !player || active->SourceEntityId!=player ||
           !(active->TimeLeft>0 && active->TimeLeft<=active->TotalTime && active->TotalTime<60)) {
            start=0; return;
        }
        float left=active->TimeLeft;
        if(!start || left>last || last-left>.25f || total!=active->TotalTime || amount>previous) {
            start=last=left; initial=previous=amount; changes=0; total=active->TotalTime;
            return;
        }
        if(left==last) return;
        if(amount<previous) ++changes;
        previous=amount; last=left;
        float time=start-left;
        if(changes>=4 && time>=.4f && time>span) {
            rate=(initial-amount)/time;
            duration=total;
            span=time;
        }
    }
};
// A snapshot can expose multiple IDs for one monster. Match all aliases to
// the previous sample, but charge each old and new group at most once.
struct DamageMeter {
    struct Health {
        int hp,es,maxHp,maxEs;
        bool counted=false;
    };
    struct Sample {
        std::unordered_map<uint32_t,size_t> ids;
        std::vector<Health> groups;
        void clear(){ids.clear();groups.clear();}
    } previous,next;
    // Keep ten seconds of cumulative samples so changing the window works immediately.
    struct Loss { Clock::time_point time; int64_t before; };
    std::deque<Loss> losses;
    int64_t cumulative=0;
    int64_t dps(int seconds) const {
        seconds=std::clamp(seconds,1,10);
        auto cutoff=last-std::chrono::seconds(seconds);
        auto first=std::upper_bound(losses.begin(),losses.end(),cutoff,
            [](auto time,const Loss& event){return time<event.time;});
        return first==losses.end()?0:(cumulative-first->before+seconds/2)/seconds;
    }
    Clock::time_point last{},lastDamage{},refreshAt{};
    std::string display="0";
    bool hasDamage=false,idle=false;
    int64_t lastActive=0;
    int window=0,interval=0;
    Clock::duration pausedTime{};
    Clock::time_point pauseStart{};
    bool paused=false;
    void sample(const std::vector<Entity>& entities,Clock::time_point wall,bool isPaused,
                int seconds,int tenths,int idleSeconds) {
        if(isPaused) {
            if(!paused)pauseStart=wall;
            paused=true;
            return;
        }
        if(paused){pausedTime+=wall-pauseStart;paused=false;}
        update(entities,wall-pausedTime,seconds,tenths,idleSeconds);
    }
    void clear(){
        paused=false;pausedTime={};pauseStart={};
        previous.clear();next.clear();losses.clear();cumulative=0;last={};
        lastDamage=refreshAt={};display="0";hasDamage=idle=false;
        lastActive=0;window=interval=0;
    }
    void update(const std::vector<Entity>& entities,Clock::time_point now,
                int seconds=1,int tenths=2,int idleSeconds=5) {
        if(now-last>=1s)previous.clear(); // Never infer damage across a sampling gap.
        last=now;
        while(!losses.empty() && now-losses.front().time>=10s)losses.pop_front();
        if(losses.empty())cumulative=0;
        next.clear();
        // Keys reference snapshot strings and must never survive this call.
        std::map<decltype(groupKey(std::declval<const Entity&>())),size_t> merged;
        int64_t delta=0;
        for(const auto& e:entities) {
            if(!damageTarget(e) || !positioned(e) || e.CurrentHP<0 || e.CurrentHP>e.MaxHP ||
               e.CurrentES<0 || e.CurrentES>e.MaxES)continue;
            auto [it,first]=merged.try_emplace(groupKey(e),next.groups.size());
            if(first)next.groups.push_back({e.CurrentHP,e.CurrentES,e.MaxHP,e.MaxES});
            if(!next.ids.emplace(e.Id,it->second).second)continue;
            auto old=previous.ids.find(e.Id);
            if(old==previous.ids.end())continue;
            auto& before=previous.groups[old->second];
            auto& after=next.groups[it->second];
            if(before.counted || after.counted || before.maxHp!=after.maxHp || before.maxEs!=after.maxEs)continue;
            int64_t lost=int64_t(std::max(0,before.hp-after.hp))+std::max(0,before.es-after.es);
            if(lost>0) {
                delta+=lost;
                before.counted=after.counted=true;
            }
        }
        for(auto& g:next.groups)g.counted=false;
        std::swap(previous,next);
        const auto delay=std::chrono::seconds(std::clamp(idleSeconds,1,10));
        bool refresh=now>=refreshAt || seconds!=window || tenths!=interval;
        if(delta) {
            losses.push_back({now,cumulative});cumulative+=delta;
            // Capture the final hit even when it lands between display refreshes.
            refresh|=!hasDamage || now-lastDamage>=delay;
            lastDamage=now;hasDamage=true;
            lastActive=dps(seconds);
        }
        bool stale=hasDamage && now-lastDamage>=delay;
        if(refresh || stale!=idle) {
            idle=stale;
            display=compact(idle || delta?lastActive:dps(seconds));
            window=seconds;interval=tenths;
            refreshAt=now+std::chrono::milliseconds(100*tenths);
        }
    }
    static std::string compact(int64_t value) {
        if(value<1000)return std::to_string(value);
        char buf[40];
        double unit=value>=999995000?1e9:value>=999995?1e6:1e3;
        snprintf(buf,sizeof(buf),"%.2f%s",std::round(value*100./unit)/100.,unit==1e9?"B":unit==1e6?"M":"K");
        return buf;
    }
};
} // namespace bars
#include "KillTimer.h"
namespace bars {
struct PanelOptions {
    bool ritual=true,stash=true,vendor=true,inventory=true,tree=true,atlas=true;
    bool operator==(const PanelOptions&) const = default;
};

struct PanelFilter {
    PanelOptions cached;
    Clock::time_point next{};
    bool hidden=false;
    static bool open(const Inventory& inv) {
        return inv.Grid.Valid && inv.TotalBoxesX>0 && inv.TotalBoxesY>0;
    }
    unsigned atlasProbe=0;
    static bool atlasSkills(const Context* ctx,unsigned probe) {
        const auto& ui=ctx->Ui;
        if(!ui.HasFindElements())return false;
        // The Atlas map can be closed while the separate skill tree is visible.
        // A HUD button or tooltip with the same caption is not the tree title.
        if(probe<2) {
            auto title=probe==0?"Atlas Skills":"ATLAS SKILLS";
            auto nodes=ui.FindElements(0,title,UiMatchKind::StringId,12,true,4);
            if(nodes.empty())return false;
            auto screen=ctx->Game.GetScreenSize();
            if(screen.Width<=0 || screen.Height<=0)return false;
            for(const auto& rect:ui.ComputeScreenRects(nodes)) {
                if(!rect.ok || rect.w<=0 || rect.h<=0)continue;
                float x=(rect.x+rect.w*.5f)/screen.Width;
                float y=(rect.y+rect.h*.5f)/screen.Height;
                if(x>=.35f && x<=.65f && y>=0 && y<=.15f)return true;
            }
            return false;
        }
        // Accept panel controls only, excluding buttons opening the tree.
        for(auto node:ui.FindElements(0,"atlas_",UiMatchKind::ControlNamePrefix,8,true,16)){
            auto name=ui.GetControlName(node);
            if(name=="atlas_skill_tree" || name=="atlas_passive_tree" ||
               name=="atlas_skills_panel" || name=="atlas_skill_tree_panel" ||
               name=="atlas_passive_tree_panel")return true;
        }
        return false;
    }
    static bool check(const Context* ctx,const PanelOptions& p,unsigned* probe=nullptr) {
        if(p.atlas) {
            auto panel=ctx->Atlas.GetPanel();
            if(panel && ctx->Ui.IsVisible(panel))return true;
            // Rotate after a miss. Keep verifying the matching clue while open.
            if(probe){
                if(atlasSkills(ctx,*probe))return true;
                *probe=(*probe+1)%3;
            }else for(unsigned i=0;i<3;++i)if(atlasSkills(ctx,i))return true;
        }
        // Shops and stash can open the backpack alongside their own panel.
        if((p.stash || p.inventory) && (ctx->Game.EnumerateStashTabs(StashDomain::Own).IsOpen() ||
                                      ctx->Game.EnumerateStashTabs(StashDomain::Guild).IsOpen()))return p.stash;
        if(!p.ritual && !p.vendor && !p.inventory)return false;
        ctx->Inventory.Scan(-1);
        if((p.ritual || p.inventory) && (open(ctx->Inventory.Get(PSDK_INVENTORY_ID_RITUAL_SHOP)) ||
            !ctx->Ui.FindElements(0,"tribute_button",UiMatchKind::ControlName,12,true,1).empty()))return p.ritual;
        if((p.vendor || p.inventory) && open(ctx->Inventory.Get(PSDK_INVENTORY_ID_NPC_SHOP)))return p.vendor;
        if(p.inventory) {
            for(const auto& inv:ctx->Inventory.GetAll()) {
                if(!open(inv))continue;
                auto name=ctx->Inventory.GetName(inv.InventoryId);
                std::string_view n=name?name:"";
                if(n=="MainInventory1" || n=="Main Inventory" || n=="Backpack" || n=="Player Inventory" ||
                   (inv.TotalBoxesX==12 && inv.TotalBoxesY==5))return true;
            }
        }
        return false;
    }
    bool hide(const Context* ctx,const PanelOptions& p,bool tree,Clock::time_point now) {
        if(tree)return p.tree;
        if(now>=next || cached!=p) {
            cached=p;
            next=now+std::chrono::milliseconds(150);
            hidden=check(ctx,p,&atlasProbe);
        }
        return hidden;
    }
};

struct Options {
    PanelOptions panels;
    EffectFilter effects;
    int iconSize=22,iconGap=2;
    float iconPixels(float k) const {return std::round(iconSize*k);}
    float gapPixels(float k) const {return std::round(iconGap*k);}
    bool showDps=true;
    bool showTtk=true;
    int ttkRarities=8; // One bit per rarity, Normal first. Unique only by default.
    int right=580,bottom=176,dpsFont=19,dpsSeconds=1,dpsTenths=2,dpsIdleSeconds=5;
    bool coverage=true;
    float damagePerPoint=10.5674f, targetFactor=1.f;
    int margin=0;
    float damage(int pool,bool single) const {
        float spent=float(std::max(pool,0));
        if(single) spent=std::min(spent,rate*duration);
        return spent*damagePerPoint*targetFactor*(1.f-margin*.01f);
    }
    float coverageFill(int pool,int hp) const {
        return hp>0 ? std::min(1.f,damage(pool,false)/hp) : 0.f;
    }
    bool singleCovers(int pool,int hp,int shield) const {
        return hp>0 && shield==0 && damage(pool,true)>=hp;
    }
    bool bar=true, calibrated=false, marker=false;
    float rate=2115.2f,duration=1.591f;
    float fill(int amount) const {
        return std::clamp(amount/(rate*duration),0.f,1.f);
    }
    bool enabled=false, icons=true, timers=true, decay=true, ids=false,damaged=false,merge=true;
    bool live=true,predict=true;
    bool ignoreReserved=true;
    bool autoReserve=true;
    float reservedPct=0;
    int usableLife(int total,int current,const Vital& health) const {
        if(!ignoreReserved || total<=0)return total;
        if(!autoReserve) {
            int points=int(std::round(std::clamp(reservedPct,0.f,100.f)*100));
            return std::max(1,int((int64_t(total)*(10000-points)+5000)/10000));
        }
        if(!health.Valid || health.Total!=total || health.ReservedFlat<0 ||
           health.ReservedPercent<0 || health.ReservedPercent>10000)return total;
        // Assume hundredths of a percent. Keep the denominator stable while taking damage.
        auto available=int64_t(total)*(10000-health.ReservedPercent)/10000-health.ReservedFlat;
        return available>0 && available>=current?int(available):total;
    }
    bool debuffsOnly=false;
    int debuffOffset=0;
    bool showIcons() const { return debuffsOnly || icons; }
    bool needDecay() const { return !debuffsOnly && (bar || decay); }
    int scale=100,offset=Style::legacyDefault,limit=5; // Legacy global field.
};
// The last handle closes on panel exit, disable or unload. No game data is shared.
struct PanelSignal {
    HANDLE event=nullptr;
    PanelSignal()=default;
    PanelSignal(const PanelSignal&)=delete;
    PanelSignal& operator=(const PanelSignal&)=delete;
    ~PanelSignal(){set(false);}
    void set(bool hide) {
        if(hide && !event) {
            wchar_t name[96];
            swprintf_s(name,L"Local\\Tenneteu.AHB.HidePanels.v1.%lu",GetCurrentProcessId());
            event=CreateEventW(nullptr,TRUE,TRUE,name);
        } else if(!hide && event) {
            CloseHandle(event);
            event=nullptr;
        }
    }
};

struct BarItem { const Entity* e; float x,y; int group; };
// Doryani and the suit have independent life and Decay. Suppress only the
// rider's drawing while mounted or while the two bar rows still intersect.
inline bool behindMech(const BarItem& rider,const BarItem& suit,float width,float height) {
    if(rider.group!=3 || suit.group!=3 ||
       basePath(*rider.e)!=L"Metadata/Monsters/Doryani/DoryaniInThePast/DoryaniPastMap" ||
       basePath(*suit.e)!=L"Metadata/Monsters/DoryaniMechSuit/DoryaniMechMap")return false;
    float distance=std::hypot(rider.e->GridPositionX-suit.e->GridPositionX,
                              rider.e->GridPositionY-suit.e->GridPositionY);
    return distance<=3 || (distance<18 && std::abs(rider.x-suit.x)<width && std::abs(rider.y-suit.y)<height);
}

struct Overlay {
    // Diagnosis only: which monsters stand exactly on a rare or unique one. All keep their bars.
    std::set<std::string> overlapsLogged;
    void logOverlap(const fs::path& dir,const Entity& part,const Entity& owner,const std::string& area) {
        auto text=MonsterNames::key(part.Path)+"\t"+MonsterNames::key(owner.Path);
        if(dir.empty() || overlapsLogged.size()>=200 || !overlapsLogged.insert(text).second)return;
        std::error_code failed;
        auto size=fs::file_size(dir/"overlaps.log",failed);
        if(!failed && size>200000)return;
        std::ofstream out(dir/"overlaps.log",std::ios::app);
        out.imbue(std::locale::classic());
        if(failed || !size)out<<"monster\towner\tmap\trarity\tlife\tmax\towner_rarity\towner_life\towner_max\tworld_distance\tsame_life\n";
        out<<text<<'\t'<<area<<'\t'<<part.Rarity<<'\t'<<part.CurrentHP<<'\t'<<part.MaxHP<<'\t'<<owner.Rarity<<'\t'
           <<owner.CurrentHP<<'\t'<<owner.MaxHP<<'\t'<<std::hypot(part.WorldX-owner.WorldX,part.WorldY-owner.WorldY)<<'\t'
           <<(part.Components.Life && part.Components.Life==owner.Components.Life)<<'\n';
    }
    PanelSignal panelSignal;
    Options opt;
    DamageMeter meter;
    PanelFilter panelFilter;
    void resetMeter(){if(meter.paused || meter.last!=Clock::time_point{})meter.clear();}
    KillTimer killTimer;
    MonsterNames monsterNames;
    ImVec4 ttkRect{}; // Where the line was drawn, for the pointer.
    // Row 0 sits at the chosen position, row 1 right above it, or below at the screen's top.
    ImVec4 meterBox(ImGuiViewport* vp,int row,const std::string& text,ImU32 color) {
        float k=vp->Size.y/1440.f;
        if(k<=0 || vp->Size.x<=0)return {};
        float size=opt.dpsFont*k;
        auto dims=ImGui::GetFont()->CalcTextSizeA(size,10000,0,text.c_str());
        float hw=std::min(vp->Size.x/2,std::max(49*k,dims.x/2+7*k));
        float hh=std::min(vp->Size.y/2,size/2+5*k);
        float x=vp->Pos.x+std::clamp(vp->Size.x-opt.right*k,hw,vp->Size.x-hw);
        float y=vp->Pos.y+std::clamp(vp->Size.y-opt.bottom*k,hh,vp->Size.y-hh);
        if(row) {
            float step=2*hh+3*k;
            y+=y-step-hh>=vp->Pos.y?-step:step;
        }
        auto dl=ImGui::GetBackgroundDrawList();
        dl->AddRectFilled({x-hw,y-hh},{x+hw,y+hh},IM_COL32(10,9,13,210),3*k);
        dl->AddRect({x-hw,y-hh},{x+hw,y+hh},IM_COL32(175,144,82,175),3*k);
        label(dl,x,y,size,color,text.c_str());
        return {x-hw,y-hh,x+hw,y+hh};
    }
    void drawMeter(ImGuiViewport* vp) {
        meterBox(vp,0,meter.display,meter.idle?IM_COL32(255,90,90,255):IM_COL32(255,230,174,255));
    }
    void drawTtk(ImGuiViewport* vp,const fs::path& dir) {
        auto kill=killTimer.latest(opt.ttkRarities);
        ttkRect=meterBox(vp,opt.showDps?1:0,"TTK "+(kill?KillTimer::text(kill->seconds):std::string("-")),IM_COL32(255,230,174,255));
        auto mouse=ImGui::GetIO().MousePos;
        if(!kill || !ImGui::IsMousePosValid(&mouse) || mouse.x<ttkRect.x || mouse.x>ttkRect.z ||
           mouse.y<ttkRect.y || mouse.y>ttkRect.w)return;
        static constexpr const char* rarity[]={"Normal","Magic","Rare","Unique"};
        static constexpr ImU32 tint[]={IM_COL32(200,200,200,255),IM_COL32(136,136,255,255),IM_COL32(255,255,119,255),IM_COL32(222,120,60,255)};
        const std::string rows[]={monsterNames.monster(dir,kill->path),rarity[kill->rarity],
                                  monsterNames.area(dir,kill->area)};
        const ImU32 colors[]={tint[kill->rarity],IM_COL32(196,193,186,255),IM_COL32(196,193,186,255)};
        float k=vp->Size.y/1440.f,size=opt.dpsFont*k,line=size+3*k,pad=8*k,w=0;
        for(auto& row:rows)w=std::max(w,ImGui::GetFont()->CalcTextSizeA(size,10000,0,row.c_str()).x);
        w+=2*pad;
        float h=3*line+2*pad;
        float x=std::clamp((ttkRect.x+ttkRect.z-w)/2,vp->Pos.x,std::max(vp->Pos.x,vp->Pos.x+vp->Size.x-w));
        float y=ttkRect.y-h-4*k;
        if(y<vp->Pos.y)y=ttkRect.w+4*k;
        auto dl=ImGui::GetForegroundDrawList();
        dl->AddRectFilled({x,y},{x+w,y+h},IM_COL32(10,9,13,240),3*k);
        dl->AddRect({x,y},{x+w,y+h},IM_COL32(175,144,82,255),3*k);
        for(int i=0;i<3;++i)
            dl->AddText(ImGui::GetFont(),size,{std::round(x+pad),std::round(y+pad+i*line)},colors[i],rows[i].c_str());
    }
    // Logs of one unique kill. Their columns time and id match the kill in ttk.log.
    static bool openLog(std::ofstream& out,const fs::path& dir,const std::string& name,const char* header) {
        std::error_code failed;
        auto file=dir/(name+".log");
        auto size=fs::file_size(file,failed);
        if(!failed && size>5000000) { // Keep one older file, so at most about 10 MB.
            fs::rename(file,dir/(name+".old.log"),failed);
            if(failed)return false;
            size=0;
        }
        out.open(file,std::ios::app);
        out.imbue(std::locale::classic());
        if(failed || !size)out<<header;
        return true;
    }
    // Its buffs, debuffs and stats: all at the first hit, then each change. Stats only have the game's number.
    void logState(const fs::path& dir,const KillTimer::Kill& k,const std::tm& local) {
        auto& h=k.history;
        std::ofstream out;
        if(!h.reads || !openLog(out,dir,"ttk_state","time\tid\tfight_s\tkind\tname\tchange\tvalue\teffectiveness\tleft_s\n"))return;
        auto row=[&](double time)->std::ostream& {
            return out<<std::put_time(&local,"%Y-%m-%d %H:%M:%S")<<'\t'<<k.id<<'\t'<<std::fixed<<std::setprecision(3)<<time<<'\t';
        };
        for(auto& c:h.changes) {
            row(c.time)<<(c.kind=='b'?"buff":c.kind=='s'?"stat":"buff_stat")<<'\t'<<c.name<<'\t'
                <<(c.action=='+'?"new":c.action=='-'?"gone":"changed")<<'\t'<<c.value.value<<'\t';
            if(c.kind=='b' && c.action!='-')out<<c.value.effect<<'\t'<<c.value.left;
            else out<<'\t';
            out<<'\n';
        }
        // What the reading cost: number of reads, then milliseconds.
        row(k.seconds)<<"cost\treads\t\t"<<h.reads<<"\t\t\n";
        row(k.seconds)<<"cost\taverage_ms\t\t"<<h.spent/h.reads<<"\t\t\n";
        row(k.seconds)<<"cost\tslowest_ms\t\t"<<h.slowest<<"\t\t\n";
    }
    static bool readState(const Context* ctx,const Entity& e,KillTimer::State& state) {
        auto& c=e.Components;
        if(c.Stats) {
            for(auto& s:ctx->Components.EnumerateStats(c.Stats))
                state[{s.Source==StatSource::Items?'s':'t',std::to_string(s.Key)}]={s.Value};
            if(state.empty())return false; // A failed read, not an enemy that lost all its stats.
        }
        if(c.Buffs)for(auto& b:ctx->Components.EnumerateAggregatedBuffs(c.Buffs))
            state[{'b',b.Name}]={b.Charges,b.Effectiveness,b.TimeLeft};
        return c.Stats || c.Buffs;
    }
    // Its life about every 0.1 s.
    void logCurve(const fs::path& dir,const KillTimer::Kill& k,const std::tm& local) {
        std::ofstream out;
        if(k.curve.empty() || !openLog(out,dir,"ttk_life","time\tid\tfight_s\tlife\tshield\tuntargetable\n"))return;
        for(auto& p:k.curve)
            out<<std::put_time(&local,"%Y-%m-%d %H:%M:%S")<<'\t'<<k.id<<'\t'<<std::fixed<<std::setprecision(3)<<p.time
               <<'\t'<<p.hp<<'\t'<<p.es<<'\t'<<p.locked<<'\n';
    }
    // One line per counted kill, to compare runs and to check the timing against the game.
    void logKills(const fs::path& dir) {
        if(dir.empty() || killTimer.fresh.empty())return;
        std::error_code failed;
        auto file=dir/"ttk.log";
        auto size=fs::file_size(file,failed);
        if(!failed && size>1000000)return;
        std::ofstream out;
        for(auto& k:killTimer.fresh) {
            if(!(opt.ttkRarities>>k.rarity&1))continue;
            if(!out.is_open()) {
                out.open(file,std::ios::app);
                out.imbue(std::locale::classic());
                if(failed || !size)out<<"time\tttk_s\tuntargetable_s\trarity\tpath\tmap\tarea_level\tmax_life\tmax_shield\tfirst_life\tlast_life\tended\tdistance\tid\n";
            }
            auto now=std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
            std::tm local{};localtime_s(&local,&now);
            out<<std::put_time(&local,"%Y-%m-%d %H:%M:%S")<<std::fixed<<std::setprecision(2)
               <<'\t'<<k.seconds<<'\t'<<k.untargetable<<'\t'<<k.rarity<<'\t'<<MonsterNames::key(k.path)<<'\t'<<k.area
               <<'\t'<<k.level<<'\t'<<k.maxHp<<'\t'<<k.maxEs<<'\t'<<k.firstHp<<'\t'<<k.lastHp
               <<'\t'<<(k.gone?"gone":"zero")<<'\t'<<k.distance<<'\t'<<k.id<<'\n';
            logCurve(dir,k,local);
            logState(dir,k,local);
        }
    }
    Profiles profiles;
    int tab=2;
    int selfTotal=0,selfUsable=0;
    Vital selfHealth{};
    char filter[512]{},member[128]{};
    Atlas atlas;
    char effectSearch[128]{};
    int effectType=0;
    bool activeOnly=false;
    uint32_t playerId=0;
    std::vector<const Atlas::Entry*> matches;
    bool effectMenu() {
        auto& f=opt.effects;
        bool changed=false;
        ImGui::TextDisabled("Choose icons for all health bars. Changes affect the overlay only.");
        if(!atlas.view || atlas.rows.empty()){ImGui::TextDisabled("Waiting for the POEFixer icon catalog.");return false;}
        if(ImGui::Button("Enable all")) {f={1,{}};changed=true;}
        ImGui::SameLine();
        if(ImGui::Button("Disable all")) {f={2,{}};changed=true;}
        ImGui::SameLine();
        if(ImGui::Button("Restore debuffs only")) {f={};changed=true;}
        ImGui::SameLine();ImGui::TextDisabled("Applies to the full catalog");
        ImGui::SetNextItemWidth(260);
        ImGui::InputTextWithHint("##effectSearch","Search name or ID",effectSearch,sizeof(effectSearch));
        ImGui::SameLine();ImGui::SetNextItemWidth(130);
        ImGui::Combo("##effectType",&effectType,"All types\0Buffs\0Debuffs\0");
        ImGui::SameLine();ImGui::Checkbox("Active on you",&activeOnly);
        auto self=cache.find(playerId);
        auto active=[&](auto& id){
            return playerId && self!=cache.end() && Clock::now()-self->second.sampled<1s &&
                std::any_of(self->second.icons.begin(),self->second.icons.end(),[&](auto& e){return e.name==id;});
        };
        matches.clear();
        for(auto& row:atlas.rows) {
            if(effectType && effectType!=(row.buff?1:2))continue;
            if(activeOnly && !active(row.id))continue;
            if(*effectSearch && !StrStrIA(row.id.c_str(),effectSearch) && !StrStrIA(row.name.c_str(),effectSearch))continue;
            matches.push_back(&row);
        }
        ImGui::TextDisabled("%d matches    /    Max icons per bar: %d",int(matches.size()),opt.limit);
        if(!opt.showIcons())ImGui::TextDisabled("Enable icons under Debuffs & Soulrend to display your selection.");
        if(activeOnly && matches.empty())ImGui::TextDisabled("No matching effects sampled. Keep your You bar and icons visible.");
        if(ImGui::BeginChild("Effect list",{0,330},ImGuiChildFlags_Borders)) {
            ImGuiListClipper clip;
            clip.Begin(int(matches.size()));
            while(clip.Step())for(int i=clip.DisplayStart;i<clip.DisplayEnd;++i) {
                auto& row=*matches[i];
                ImGui::PushID(row.id.c_str());
                bool on=f.allows(row.id,row.buff);
                ImGui::BeginGroup();
                if(ImGui::Checkbox("##enabled",&on)){f.toggle(row.id);changed=true;}
                ImGui::SameLine();
                if(row.cell>=0) {
                    unsigned x=64*(row.cell%(atlas.w/64)),y=64*(row.cell/(atlas.w/64));
                    ImGui::Image((ImTextureID)(uintptr_t)atlas.view.Get(),{32,32},
                        {(x+.5f)/atlas.w,(y+.5f)/atlas.h},{(x+63.5f)/atlas.w,(y+63.5f)/atlas.h});
                } else ImGui::Dummy({32,32});
                ImGui::SameLine();ImGui::BeginGroup();
                ImGui::TextUnformatted(row.name.c_str());ImGui::SameLine();
                ImGui::TextColored(row.buff?ImVec4(.4f,.9f,.65f,1):ImVec4(1,.65f,.4f,1),"%s%s",row.buff?"Buff":"Debuff",active(row.id)?"  /  Active on you":"");
                ImGui::TextDisabled("%s",row.id.c_str());
                ImGui::EndGroup();ImGui::EndGroup();ImGui::PopID();
            }
        }
        ImGui::EndChild();
        return changed;
    }
    std::unordered_map<uint32_t,Status> cache;
    std::unordered_map<uint32_t,TargetHint> hints;
    void clear() { panelSignal.set(false);panelFilter={};resetMeter();killTimer.clear();selfTotal=selfUsable=0; cache.clear(); hints.clear(); visible=overlaps=0; }
    uint64_t area=0,frame=0;
    unsigned visible=0,overlaps=0;
    void settings(fs::path dir,bool save) {
        if(dir.empty())return;
        auto file=dir/"bars.ini";
        if(save) {
            std::ofstream out(file);
            out<<opt.enabled<<' '<<opt.icons<<' '<<opt.timers<<' '<<opt.decay<<' '<<opt.ids<<' '
               <<opt.damaged<<' '<<opt.merge<<' '<<opt.scale<<' '<<opt.offset<<' '<<opt.limit
               <<' '<<opt.bar<<' '<<opt.rate<<' '<<opt.duration<<' '<<opt.calibrated
               <<' '<<opt.coverage<<' '<<opt.damagePerPoint<<' '<<opt.targetFactor<<' '<<opt.margin
               <<' '<<opt.live<<' '<<opt.predict<<' '<<opt.debuffsOnly<<' '<<opt.debuffOffset;
            profiles.save(out);
            out<<"\nDecayMarker "<<opt.marker<<"\nUsableLife "<<opt.ignoreReserved<<' '<<opt.autoReserve<<' '<<opt.reservedPct;
            out<<"\nIcons "<<opt.iconSize<<' '<<opt.iconGap
               <<"\nDPS "<<opt.showDps<<' '<<opt.right<<' '<<opt.bottom<<' '<<opt.dpsFont<<' '<<opt.dpsSeconds<<' '<<opt.dpsTenths<<' '<<opt.dpsIdleSeconds;
            auto& p=opt.panels;
            out<<"\nPanels "<<p.ritual<<' '<<p.stash<<' '<<p.vendor<<' '<<p.inventory<<' '<<p.tree<<' '<<p.atlas;
            opt.effects.save(out);
            out<<"\nTTK "<<opt.showTtk<<' '<<opt.ttkRarities;
        } else {
            Options v;
            std::ifstream in(file);
            if(in>>v.enabled>>v.icons>>v.timers>>v.decay>>v.ids>>v.damaged>>v.merge>>v.scale>>v.offset>>v.limit
               && v.scale>=65 && v.scale<=200 && v.offset>=-120 && v.offset<=180 && v.limit>=1 && v.limit<=8) {
                opt=v;
                if(in>>v.bar>>v.rate>>v.duration>>v.calibrated && v.rate>=1 && v.rate<=1e8f &&
                   v.duration>=.01f && v.duration<60) {
                    opt=v;
                    if(in>>v.coverage>>v.damagePerPoint>>v.targetFactor>>v.margin &&
                       v.damagePerPoint>=.001f && v.damagePerPoint<=100000 && v.targetFactor>=0 &&
                       v.targetFactor<=10 && v.margin>=0 && v.margin<=90) {
                        opt=v;
                        if(in>>v.live>>v.predict) {
                            opt=v;
                            if(in>>v.debuffsOnly>>v.debuffOffset && v.debuffOffset>=-120 && v.debuffOffset<=180)opt=v;
                        }
                    }
                }
                Profiles loaded;
                if(loaded.load(in)) {
                    profiles=std::move(loaded);
                    std::string key;
                    bool marker;
                    if(in>>key>>marker && key=="DecayMarker")opt.marker=marker;
                    bool ignore,automatic;float percent;
                    if(in>>key>>ignore>>automatic>>percent && key=="UsableLife" && percent>=0 && percent<=100) {
                        opt.ignoreReserved=ignore;opt.autoReserve=automatic;opt.reservedPct=percent;
                    }
                    int size,gap,x,y,font;bool show;
                    if(in>>key>>size>>gap && key=="Icons" && size>=12 && size<=48 && gap>=0 && gap<=20) {
                        opt.iconSize=size;opt.iconGap=gap;
                    }
                    if(in>>key>>show>>x>>y>>font && key=="DPS" && x>=0 && x<=6000 && y>=0 && y<=1440 && font>=10 && font<=48) {
                        opt.showDps=show;opt.right=x;opt.bottom=y;opt.dpsFont=font;
                        int seconds;
                        if(in>>seconds && seconds>=1 && seconds<=10) {
                            opt.dpsSeconds=seconds;
                            int tenths;
                            if(in>>tenths && tenths>=1 && tenths<=10) {
                                opt.dpsTenths=tenths;
                                int idle;
                                if(in>>idle && idle>=1 && idle<=10)opt.dpsIdleSeconds=idle;
                            }
                        }
                    }
                    PanelOptions p;
                    if(in>>key && key=="Panels" && in>>p.ritual>>p.stash>>p.vendor>>p.inventory>>p.tree>>p.atlas)
                    {
                        opt.panels=p;
                        opt.effects.load(in);
                        bool ttk;int rarities;
                        if(in>>key>>ttk>>rarities && key=="TTK" && rarities>=0 && rarities<=15) {
                            opt.showTtk=ttk;opt.ttkRarities=rarities;
                        }
                    }
                }
                else for(auto& g:profiles.groups){g.offset=opt.offset-Style::legacyDefault;g.damaged=opt.damaged;}
            }
        }
    }
    void label(ImDrawList* dl,float x,float y,float size,ImU32 color,const char* text) {
        auto font=ImGui::GetFont();
        float half=font->CalcTextSizeA(size,10000,0,text).x*.5f;
        x=std::round(x-half); y=std::round(y-size*.5f);
        if(profiles.shadow)dl->AddText(font,size,{x+1,y+1},0xff000000,text);
        dl->AddText(font,size,{x,y},color,text);
    }
    void paint(ImDrawList* dl,const Entity& e,const Status& s,float x,float y,float k,bool selected,bool stylePreview=false) {
        int r=s.anim.group>=0?s.anim.group:std::clamp(e.Rarity,0,3);
        auto& g=profiles.groups[r];
        constexpr ImU32 ink=IM_COL32(8,7,13,249),lavender=IM_COL32(224,175,255,255);
        float w=std::max(4.f,std::round(g.width*k)),h=std::max(2.f,std::round(g.height*k));
        float l=std::round(x-w/2),right=l+w,top=std::round(y)-h;
        char text[96];
        if(opt.debuffsOnly && !stylePreview) {
            if(s.icons.empty()) return;
            top=std::round(y);
        } else {
            float life=std::clamp(float(e.CurrentHP)/std::max(1,e.MaxHP),0.f,1.f);
            if(g.life) {
                float edge=l+std::max(1.f,std::round(w*life));
                dl->AddRectFilled({l-2,top-2},{right+2,top+h+2},ink);
                dl->AddRectFilled({l,top},{right,top+h},IM_COL32(44,23,31,255));
                if(profiles.trail && s.anim.tail>life)
                    dl->AddRectFilled({l,top},{l+w*s.anim.tail,top+h},profiles.trailColor);
                auto shade=ImGui::ColorConvertU32ToFloat4(g.hp);
                shade.x*=.63f;shade.y*=.63f;shade.z*=.63f;
                auto dark=ImGui::ColorConvertFloat4ToU32(shade);
                dl->AddRectFilledMultiColor({l,top},{edge,top+h},g.hp,g.hp,dark,dark);
                for(int i=1;i<g.segments;++i) {
                    float xx=std::round(l+w*i/g.segments);
                    dl->AddLine({xx,top},{xx,top+h},IM_COL32(0,0,0,150));
                }
                if(profiles.cull && r<4 && profiles.threshold[r]>0) {
                    float xx=l+w*profiles.threshold[r]*.01f;
                    dl->AddLine({xx,top-1},{xx,top+h+1},profiles.cullColor,std::max(1.f,k));
                }
                if(r<4 && opt.bar && opt.marker && s.decay>0 && e.MaxHP>0) {
                    float estimate=opt.damage(s.decay,false);
                    if(estimate>0) {
                        float thick=std::min(w,std::max(2.f,std::round(2*k)));
                        float xx=std::clamp(std::round(l+w*std::min(1.f,estimate/e.MaxHP)-thick*.5f),l,right-thick);
                        bool covered=estimate>=e.CurrentHP;
                        dl->AddRectFilled({xx-1,top},{xx+thick+1,top+h},ink);
                        dl->AddRectFilled({xx,top},{xx+thick,top+h},
                            covered?IM_COL32(243,192,255,255):IM_COL32(194,126,255,255));
                        if(opt.singleCovers(s.decay,e.CurrentHP,e.CurrentES))
                            dl->AddRectFilled({xx,top},{xx+thick,top+std::min(2.f,h/2)},IM_COL32(255,209,75,255));
                    }
                }
                if(g.frame || selected)dl->AddRect({l-1,top-1},{right+1,top+h+1},selected?IM_COL32_WHITE:g.border);
            } else top=y;
            if(g.shield && e.MaxES>0 && e.CurrentES>0) {
                float end=l+w*std::clamp(float(e.CurrentES)/e.MaxES,0.f,1.f);
                dl->AddRectFilled({l-1,top-6*k},{right+1,top-1},ink);
                dl->AddRectFilled({l,top-5*k},{end,top-2*k},g.es);
                top-=5*k;
            }
            if(r==6 && profiles.mana && s.anim.mana>=0) {
                dl->AddRectFilled({l-1,y+1},{right+1,y+6*k},ink);
                dl->AddRectFilled({l,y+2*k},{l+w*s.anim.mana,y+5*k},IM_COL32(58,126,244,255));
                y+=6*k;
            }
            if(r<4 && opt.bar && !opt.marker && (s.decay>=0 || s.tracker)) {
                float t=std::round(y)+3, depth=std::max(3.f,std::round(4*k));
                dl->AddRectFilled({l-1,t-1},{right+1,t+depth+1},ink);
                dl->AddRectFilled({l,t},{right,t+depth},IM_COL32(45,24,64,255));
                float fraction=opt.coverage?opt.coverageFill(s.decay,e.CurrentHP):opt.fill(s.decay);
                bool full=fraction>=1 && (opt.coverage || opt.calibrated);
                if(fraction>0) {
                    float end=l+(fraction>=1?w:std::clamp(std::floor(w*fraction),1.f,w-1));
                    ImU32 a=full?IM_COL32(243,192,255,255):IM_COL32(194,126,255,255);
                    ImU32 b=full?IM_COL32(194,87,255,255):IM_COL32(119,49,203,255);
                    dl->AddRectFilledMultiColor({l,t},{end,t+depth},a,a,b,b);
                }
                if(opt.coverage && opt.singleCovers(s.decay,e.CurrentHP,e.CurrentES))
                    dl->AddRect({l-1,t-1},{right+1,t+depth+1},IM_COL32(255,209,75,255));
                if(opt.coverage || !opt.calibrated || s.decay<0)
                    label(dl,right+6*k,t+depth/2,13*k,lavender,s.decay<0?"?":"~");
                y=t+depth+1;
            }
            if(opt.ids || selected || g.text) {
                std::string tag;
                if(opt.ids || selected) tag="#"+std::to_string(e.Id)+"  ";
                if(g.text==1 || g.text==4)tag+=std::to_string(int(std::ceil(life*100)))+"%";
                if(g.text==4)tag+="  ";
                if(g.text>=2)tag+=std::to_string(e.CurrentHP);
                if(g.text==3)tag+=" / "+std::to_string(e.MaxHP);
                label(dl,x,y+(profiles.font*.5f+3)*k,profiles.font*k,g.fg,tag.c_str());
            }
        }
        float icon=opt.iconPixels(k),gap=opt.gapPixels(k);
        float iconScale=icon/22.f;
        const Effect* shown[8];
        int n=0;
        if(opt.showIcons())for(auto& effect:s.icons) {
            if(!opt.effects.allows(effect.name,atlas.buffs.contains(effect.name)))continue;
            shown[n++]=&effect;
            if(n>=opt.limit || n==8)break;
        }
        bool badge=(stylePreview || !opt.debuffsOnly) && opt.decay && (s.decay>=0 || s.tracker);
        float badgeW=0;
        if(badge) {
            if(s.decay>=0) snprintf(text,sizeof(text),"D %d",s.decay);
            else strcpy_s(text,"D ?");
            badgeW=ImGui::GetFont()->CalcTextSizeA(13*std::min(k,iconScale),10000,0,text).x+10*k;
        }
        float left=std::round(x-(n*(icon+gap)-(n&&!badge?gap:0)+badgeW)/2);
        float bottom=top-(4+opt.debuffOffset)*k,up=bottom-icon;
        if(badge) {
            dl->AddRectFilled({left,up},{left+badgeW,bottom},IM_COL32(38,15,55,250),2);
            dl->AddRect({left,up},{left+badgeW,bottom},IM_COL32(176,106,231,255),2);
            label(dl,left+badgeW/2,up+icon/2,13*std::min(k,iconScale),lavender,text);
            left+=badgeW+gap;
        }
        for(int i=0;i<n;++i,left+=icon+gap) {
            auto& b=*shown[i];
            dl->AddRectFilled({left-1,up-1},{left+icon+1,bottom+1},ink);
            auto it=atlas.cells.find(b.name);
            bool image=atlas.view && it!=atlas.cells.end();
            if(image) {
                unsigned col=it->second%(atlas.w/64),row=it->second/(atlas.w/64);
                dl->AddImage((ImTextureID)(uintptr_t)atlas.view.Get(),{left,up},{left+icon,bottom},
                   {(64*col+0.5f)/atlas.w,(64*row+0.5f)/atlas.h},{(64*col+63.5f)/atlas.w,(64*row+63.5f)/atlas.h});
            } else {
                const char* names[]={"SR","W","Ds","C","H","?"};
                label(dl,left+icon/2,up+6*iconScale,11*iconScale,lavender,names[b.rank]);
            }
            bool stack=b.count>1 || b.name=="withered";
            if(stack || (opt.timers && b.seconds>0)) {
                if(stack) snprintf(text,sizeof(text),"%d",b.count);
                else snprintf(text,sizeof(text),b.seconds<10?"%.1f":"%.0f",b.seconds);
                dl->AddRectFilled({left,bottom-11*iconScale},{left+icon,bottom},IM_COL32(4,3,9,175));
                label(dl,left+icon/2,bottom-5.8f*iconScale,11*iconScale,IM_COL32_WHITE,text);
            }
            dl->AddRect({left,up},{left+icon,bottom},b.rank==0?lavender:IM_COL32(169,146,115,245));
        }
    }
    void faded(ImDrawList* dl,const Entity& e,const Status& s,float k,bool selected) {
        auto vp=ImGui::GetMainViewport();
        int start=dl->VtxBuffer.Size;
        paint(dl,e,s,vp->Pos.x+s.anim.x,vp->Pos.y+s.anim.y,k,selected);
        if(s.anim.alpha<1)for(int i=start;i<dl->VtxBuffer.Size;++i) {
            auto& c=dl->VtxBuffer[i].col;
            c=(c&0xffffffu)|(ImU32((c>>24)*s.anim.alpha)<<24);
        }
    }
    float modelHeight(const Entity& e) const {
        if(!profiles.autoHeight)return float(profiles.height);
        return std::isfinite(e.ModelBoundsZ)?std::min(400.f,std::abs(e.ModelBoundsZ)):0.f;
    }
    // The settings window can be a different size from the game overlay.
    float overlayHeight=0;
    float barScale() const {
        float height=overlayHeight>0?overlayHeight:ImGui::GetMainViewport()->Size.y;
        return opt.scale*.01f*(profiles.scaleResolution?std::clamp(height/1080.f,.85f,1.6f):1.f);
    }
    void draw(const Context* ctx,const fs::path& dir,uint32_t selected) {
        auto viewport=ImGui::GetMainViewport();
        if(viewport->Size.y>0)overlayHeight=viewport->Size.y;
        visible=overlaps=0;
        if(!opt.enabled || !ctx->Game.IsInGame()) { clear(); return; }
        bool players=profiles.groups[5].enabled && !profiles.party.empty();
        auto snap=players?ctx->Game.GetSnapshot():ctx->Game.GetSnapshot(EntityType::Monster);
        if((snap.IsTown && !profiles.town) || (snap.IsHideout && !profiles.hideout)){clear();return;}
        if(profiles.groups[6].enabled && snap.Player.Id)snap.Entities.push_back(snap.Player);
        float dt=std::clamp(ImGui::GetIO().DeltaTime,.001f,.25f);
        if(snap.AreaChangeCounter!=area){clear();area=snap.AreaChangeCounter;}
        auto now=Clock::now();
        if(opt.showDps && !snap.IsTown && !snap.IsHideout) {
            meter.sample(snap.Entities,now,snap.IsPaused,opt.dpsSeconds,opt.dpsTenths,opt.dpsIdleSeconds);
            drawMeter(ImGui::GetMainViewport());
        } else resetMeter();
        if(opt.showTtk && !snap.IsTown && !snap.IsHideout) {
            killTimer.sample(snap.Entities,snap.Player,snap.CurrentAreaName,snap.CurrentAreaLevel,now,snap.IsPaused,[&](const Entity& e){
                if(e.IsSleeping || e.EntityState==EntityState::PinnacleBossHidden)return true;
                auto flags=e.Components.Targetable?ctx->Components.ReadTargetable(e.Components.Targetable):Targetable{};
                return flags.Valid && (!flags.IsTargetable || flags.HiddenFromPlayer);
            },[&](const Entity& e,KillTimer::State& state){return readState(ctx,e,state);});
            logKills(dir);
            drawTtk(ImGui::GetMainViewport(),dir);
        } else killTimer.clear();
        playerId=snap.Player.Id;
        bool hidePanels=panelFilter.hide(ctx,opt.panels,snap.IsSkillTreeVisible,now);
        panelSignal.set(hidePanels);
        if(hidePanels) {
            cache.clear();hints.clear();
            return;
        }
        if(opt.showIcons()) atlas.load(ctx->D3DDevice,dir);
        ++frame;
        float k=barScale();
        using Item=BarItem;
        std::vector<Item> list;
        std::map<decltype(groupKey(snap.Player)),size_t> groups;
        std::unordered_set<uint32_t> ids;
        selfTotal=selfUsable=0;
        for(auto& e:snap.Entities) {
            int group=profiles.classify(e,snap.Player.Id);
            if(group<0 || !profiles.groups[group].enabled || !positioned(e) || !ids.insert(e.Id).second)continue;
            if(group==6 && opt.ignoreReserved) {
                auto addr=e.Components.Life?e.Components.Life:snap.Player.Components.Life;
                selfHealth=opt.autoReserve && addr?ctx->Components.ReadLife(addr).Health:Vital{};
                selfTotal=e.MaxHP;
                selfUsable=opt.usableLife(e.MaxHP,e.CurrentHP,selfHealth);
                e.MaxHP=selfUsable;
                e.CurrentHP=std::min(e.CurrentHP,e.MaxHP);
            }
            auto& style=profiles.groups[group];
            if(style.damaged && e.CurrentHP>=e.MaxHP && e.Id!=selected) continue;
            float x=0,y=0;
            float height=modelHeight(e);
            if(!ctx->Render.WorldToScreen(e.WorldX,e.WorldY,e.WorldZ+height,x,y) ||
                !std::isfinite(x) || !std::isfinite(y) ||
                x<0 || y<0 || x>viewport->Size.x || y>viewport->Size.y) continue;
            auto& hint=hints[e.Id];
            hint.seen=frame;
            if(now>=hint.deadline) {
                hint.flags=e.Components.Targetable?ctx->Components.ReadTargetable(e.Components.Targetable):Targetable{};
                hint.deadline=now+100ms;
            }
            if(hint.flags.Valid && hint.flags.HiddenFromPlayer) continue;
            Item item{&e,x,y,group};
            if(opt.merge && group<4) {
                auto [it,first]=groups.try_emplace(groupKey(e),list.size());
                if(!first) {
                    ++overlaps;
                    auto& current=list[it->second];
                    if(priority(e,hint.flags)>priority(*current.e,hints.at(current.e->Id).flags))current=item;
                    continue;
                }
            }
            list.push_back(item);
        }
        std::erase_if(hints,[&](auto& pair){return pair.second.seen!=frame;});
        // Use the oldest status first so dense groups cannot starve the same targets.
        for(auto& item:list) {
            auto& e=*item.e;
            auto& state=cache[e.Id];
            state.seen=frame;
            if(opt.live && e.Components.Render) {
                auto r=ctx->Components.ReadRender(e.Components.Render);
                float x,y;
                float height=modelHeight(e);
                if(r.Valid && std::isfinite(r.WorldX) && std::isfinite(r.WorldY) && std::isfinite(r.WorldZ) &&
                   ctx->Render.WorldToScreen(r.WorldX,r.WorldY,r.WorldZ+height,x,y) &&
                   std::isfinite(x) && std::isfinite(y) && std::hypot(x-item.x,y-item.y)<300*k) {
                    item.x=x; item.y=y;
                }
            }
            if(opt.predict)state.motion.update(item.x,item.y,now);
            else state.motion={};
            auto& anim=state.anim;
            anim.group=item.group;
            anim.mana=item.group==6 && snap.Vitals.MaxMP>0?
                std::clamp(float(snap.Vitals.CurrentMP)/snap.Vitals.MaxMP,0.f,1.f):-1.f;
            anim.step(profiles,item.x,item.y-profiles.groups[item.group].screenOffset(k),
                      std::clamp(float(e.CurrentHP)/e.MaxHP,0.f,1.f),dt);
        }
        if(opt.merge && list.size()>1) {
            for(auto& rider:list) {
                if(rider.group!=3 || basePath(*rider.e)!=L"Metadata/Monsters/Doryani/DoryaniInThePast/DoryaniPastMap")continue;
                const auto& g=profiles.groups[3];
                for(auto& suit:list) {
                    if(!behindMech(rider,suit,(g.width+4)*k,(g.height+opt.iconSize+16)*k))continue;
                    auto& state=cache.at(rider.e->Id);
                    state.last.Id=0; // Do not fade the suppressed row over the suit.
                    rider.group=-1;
                    ++overlaps;
                    break;
                }
            }
            for(auto& part:list)for(auto& owner:list)
                if(part.group>=0 && part.group<owner.group && (owner.group==2 || owner.group==3) &&
                   std::hypot(part.e->WorldX-owner.e->WorldX,part.e->WorldY-owner.e->WorldY)<=3)
                    logOverlap(dir,*part.e,*owner.e,snap.CurrentAreaName);
            std::erase_if(list,[](const Item& item){return item.group<0;});
        }
        std::sort(list.begin(),list.end(),[&](const Item& a,const Item& b){
            auto aa=cache.at(a.e->Id).sampled,bb=cache.at(b.e->Id).sampled;
            return aa!=bb?aa<bb:a.e->Id<b.e->Id;
        });
        int budget=10;
        auto dl=ImGui::GetBackgroundDrawList();
        for(auto& item:list) {
            auto& e=*item.e;
            auto& s=cache.at(e.Id);
            if((budget>0 || e.Id==selected) && now-s.sampled>=100ms) {
                --budget;
                s.sampled=now;
                auto comp=e.Components;
                if(e.Id==selected) if(auto wc=ctx->Entities.GetWatchedComponents(e.Id)) {
                    if(wc->Buffs)comp.Buffs=wc->Buffs;
                    if(wc->Stats)comp.Stats=wc->Stats;
                }
                s.icons.clear(); s.tracker=false; s.decay=-1;
                if(opt.showIcons() || opt.needDecay()) {
                    if(comp.Buffs)aggregate(s,ctx->Components.EnumerateBuffs(comp.Buffs),atlas);
                    if(item.group<4 && opt.needDecay() && comp.Stats && (s.tracker || e.Id==selected || !comp.Buffs))
                        for(auto& st:ctx->Components.EnumerateStats(comp.Stats))
                            if(st.Key==decayKey && st.Source==StatSource::Items) s.decay=st.Value;
                }
            }
            if(opt.debuffsOnly && s.icons.empty())continue;
            if(profiles.fade) {
                auto& last=s.last;
                last.Id=e.Id;last.Rarity=e.Rarity;last.CurrentHP=e.CurrentHP;last.MaxHP=e.MaxHP;
                last.CurrentES=e.CurrentES;last.MaxES=e.MaxES;
            }
            faded(dl,e,s,k,e.Id==selected);
            ++visible;
        }
        for(auto it=cache.begin();it!=cache.end();) {
            auto& s=it->second;
            if(s.seen==frame){++it;continue;}
            if(profiles.fade && s.last.Id && (s.anim.alpha-=dt*8)>0) {
                faded(dl,s.last,s,k,false);++it;
            } else it=cache.erase(it);
        }
    }
    static bool colour(const char* title,ImU32& value) {
        auto v=ImGui::ColorConvertU32ToFloat4(value);
        if(!ImGui::ColorEdit3(title,&v.x,ImGuiColorEditFlags_NoInputs))return false;
        value=ImGui::ColorConvertFloat4ToU32(v);return true;
    }
    bool preview() {
        bool clicked=false;
        auto dl=ImGui::GetWindowDrawList();
        const float k=barScale(),avail=std::max(1.f,ImGui::GetContentRegionAvail().x);
        float time=float(ImGui::GetTime());
        ImGui::TextColored({.40f,.87f,.62f,1},"Preview");
        ImGui::SameLine();ImGui::TextDisabled("Click a bar to edit its group");
        if(opt.debuffsOnly){ImGui::SameLine();ImGui::TextDisabled(" /  Debuffs only is on in game");}

        // Fit the layout around the bars, keeping their actual pixel scale.
        constexpr int counts[]={1,2,3,4,1,1,1};
        float widths[7],above=36,below=24;
        for(int i=0;i<7;++i) {
            const auto& g=profiles.groups[i];
            widths[i]=std::max(g.width*k+22,ImGui::CalcTextSize(names[i]).x+36);
            if(g.text || opt.ids) {
                std::string tag=opt.ids?"#106  ":"";
                if(g.text)tag+=g.text==3?"30000 / 30000":g.text==4?"100%  30000":g.text==2?"30000":"100%";
                widths[i]=std::max(widths[i],ImGui::CalcTextSize(tag.c_str()).x*profiles.font*k/ImGui::GetFontSize()+12);
            }
            int icons=opt.showIcons()?std::min(counts[i],opt.limit):0;
            bool badge=i<4 && opt.decay;
            float body=(g.life?g.height:0)+(g.shield?5:0);
            float under=i==6 && profiles.mana?6.f:0.f;
            if(i<4 && opt.bar && !opt.marker) {
                under=4+5/k;
                widths[i]=std::max(widths[i],g.width*k+28*k+10);
            }
            if(icons || badge) {
                float gap=opt.gapPixels(k);
                float row=icons*(opt.iconPixels(k)+gap);
                if(badge)row+=ImGui::GetFont()->CalcTextSizeA(13*k,10000,0,"D 3000").x+10*k;
                widths[i]=std::max(widths[i],row+16);
                above=std::max(above,10+k*(g.offset+body+4+opt.iconSize+opt.debuffOffset));
                below=std::max(below,8-k*(g.offset+(g.life?g.height:0)+4+opt.debuffOffset));
            }
            above=std::max(above,8+k*(g.offset+body));
            below=std::max(below,6+k*(under+(g.text || opt.ids?profiles.font+3:0)-g.offset));
        }
        float height=above+below+ImGui::GetFontSize()+10;
        int last=0;
        float extra=0;
        for(int i=0;i<7;++i) {
            if(i==last) {
                float used=widths[last++];
                while(last<7 && used+widths[last]<=avail)used+=widths[last++];
                extra=std::max(0.f,std::floor((avail-used)/(last-i)));
                auto pos=ImGui::GetCursorScreenPos();
                constexpr auto light=IM_COL32(53,47,40,255),dark=IM_COL32(19,17,17,255);
                dl->AddRectFilledMultiColor(pos,{pos.x+avail,pos.y+height},light,light,dark,dark);
            } else ImGui::SameLine(0,0);
            float width=std::min(avail,widths[i]+extra);
            ImGui::PushID(i);
            auto& g=profiles.groups[i];
            auto p=ImGui::GetCursorScreenPos();
            float cx=p.x+width*.5f;
            if(ImGui::InvisibleButton("group",{width,height})){tab=i;clicked=true;}
            bool hover=ImGui::IsItemHovered();
            if(hover)ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            ImVec2 end{p.x+width,p.y+height};
            if(tab==i || hover)dl->AddRectFilled({p.x+2,p.y+3},{end.x-2,end.y-3},
                tab==i?IM_COL32(44,63,84,218):IM_COL32(70,80,90,120),5);
            dl->PushClipRect(p,end,true);
            Entity e{};e.Id=100+i;e.Rarity=std::min(i,3);e.MaxHP=i<4?30000:1000;
            float phase=std::fmod(time*.18f+i*.133f,1.f);
            float fraction=1-.09f*std::floor(phase*11);
            e.CurrentHP=int(std::round(fraction*e.MaxHP));
            if(i==6) {
                int total=selfTotal>0?selfTotal:2178;
                int usable=opt.autoReserve?(selfUsable>0?selfUsable:735):opt.usableLife(total,0,{});
                e.MaxHP=opt.ignoreReserved?usable:total;
                e.CurrentHP=std::max(1,int(std::round(fraction*usable)));
            }
            e.MaxES=100;e.CurrentES=int(85*(1-phase));
            Status sample;sample.anim.group=i;sample.anim.mana=.6f;
            sample.anim.tail=std::min(1.f,fraction+.09f*(1-std::fmod(phase*11,1.f)));
            if(i<4)sample.decay=300+int(2700*phase);
            if(opt.showIcons()) {
                float left=1-phase;
                if(i<4)sample.icons={{"withered",1+int(phase*9),5,1},{"curse_chaos_weakness",1,5*left,2},
                                     {"contagion",1,3*left,3},{"hinder",1,2*left,4}};
                else sample.icons={{"hinder",1,3*left,4}};
                sample.icons.resize(counts[i]);
            }
            paint(dl,e,sample,cx,p.y+above-g.offset*k,k,false,true);
            auto size=ImGui::CalcTextSize(names[i]);
            ImVec2 labelPos{cx-size.x*.5f+6,end.y-size.y-7};
            if(!g.enabled)dl->AddRectFilled({p.x+2,p.y+3},{end.x-2,labelPos.y-2},IM_COL32(19,24,32,90),5);
            dl->AddCircleFilled({labelPos.x-9,labelPos.y+size.y*.5f},3,g.enabled?g.border:IM_COL32(127,136,149,255));
            dl->AddText(labelPos,tab==i?IM_COL32_WHITE:IM_COL32(196,193,186,255),names[i]);
            dl->PopClipRect();
            if(hover)ImGui::SetTooltip("%s  /  %s  /  %d x %d",names[i],g.enabled?"On":"Off",g.width,g.height);
            ImGui::PopID();
        }
        return clicked;
    }
    bool appearance() {
        auto& g=profiles.groups[tab];
        bool changed=false;
        ImGui::PushID(tab);
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(g.border),"%s",names[tab]);
        ImGui::SameLine();changed|=ImGui::Checkbox("Show this group",&g.enabled);
        ImGui::SameLine();
        if(ImGui::Button("Reset group")){
            g=preset(tab);
            if(tab==6){opt.ignoreReserved=true;opt.autoReserve=true;opt.reservedPct=0;}
            changed=true;
        }
        if(tab==4)ImGui::TextWrapped("Includes friendly monsters. The SDK does not identify their owner.");
        if(tab==5) {
            ImGui::TextWrapped("Only listed character names are shown. Party membership is not available from the SDK.");
            ImGui::SetNextItemWidth(-110);
            ImGui::InputText("##member",member,sizeof(member));ImGui::SameLine();
            if(ImGui::Button("Add name") && member[0]){profiles.party.insert(member);member[0]=0;changed=true;}
            changed|=removeRows(profiles.party);
        }
        if(opt.debuffsOnly)ImGui::TextDisabled("To show bars in game, turn off Debuffs only under Debuffs & Soulrend.");
        if(ImGui::BeginTable("appearance",2,ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn();ImGui::SeparatorText("Bars");
            changed|=ImGui::Checkbox("Only when damaged",&g.damaged);
            changed|=ImGui::Checkbox("Life",&g.life);
            changed|=ImGui::Checkbox("Energy shield",&g.shield);
            changed|=ImGui::Checkbox("Rarity frame",&g.frame);
            if(tab==6) {
                changed|=ImGui::Checkbox("Mana",&profiles.mana);
                changed|=ImGui::Checkbox("Ignore reserved life",&opt.ignoreReserved);
                if(opt.ignoreReserved) {
                    changed|=ImGui::Checkbox("Automatic reservation",&opt.autoReserve);
                    ImGui::SetNextItemWidth(240);
                    if(ImGui::SliderFloat("Reserved life",&opt.reservedPct,0.f,100.f,"%.2f%%",ImGuiSliderFlags_AlwaysClamp)) {
                        opt.autoReserve=false;changed=true;
                    }
                    if(ImGui::IsItemHovered())ImGui::SetTooltip("Adjust to use a manual percentage. Ctrl-click to type an exact value.");
                    if(selfTotal>0)ImGui::TextDisabled("%s usable life %d / %d",opt.autoReserve?"Auto":"Manual",selfUsable,selfTotal);
                }
            }
            changed|=slider("Width",g.width,30,300);
            changed|=slider("Height",g.height,2,32);
            changed|=slider("Segments",g.segments,1,20,"%d");
            changed|=slider("Vertical offset",g.offset,-Style::anchor,180);
            ImGui::TextDisabled("0 = %d px above model at 100%% scale",Style::anchor);
            ImGui::TableNextColumn();ImGui::SeparatorText("Text and colours");
            changed|=ImGui::Combo("Text",&g.text,"None\0Percent\0Life\0Life / Max\0Percent + life\0");
            changed|=colour("Life colour",g.hp);
            changed|=colour("Energy shield colour",g.es);
            changed|=colour("Frame colour",g.border);
            changed|=colour("Text colour",g.fg);
            ImGui::EndTable();
        }
        ImGui::PopID();return changed;
    }
    static bool slider(const char* name,int& n,int a,int b,const char* fmt="%d px") {
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x*.51f);
        return ImGui::SliderInt(name,&n,a,b,fmt,ImGuiSliderFlags_AlwaysClamp);
    }
    static bool removeRows(std::set<std::string>& values) {
        bool changed=false;
        for(auto it=values.begin();it!=values.end();) {
            ImGui::PushID(it->c_str());
            bool remove=ImGui::SmallButton("Remove");
            ImGui::SameLine();ImGui::TextWrapped("%s",it->c_str());
            ImGui::PopID();
            if(remove){it=values.erase(it);changed=true;}else ++it;
        }
        return changed;
    }
    bool behaviour() {
        bool changed=false;auto& p=profiles;
        if(ImGui::BeginTable("behaviour",2,ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn();ImGui::SeparatorText("Where to show");
            changed|=ImGui::Checkbox("In towns",&p.town);
            changed|=ImGui::Checkbox("In hideouts",&p.hideout);
            ImGui::SeparatorText("Motion");
            changed|=ImGui::Checkbox("Smooth movement",&p.smooth);
            changed|=slider("Smoothing",p.smoothing,1,200,"%d ms");
            changed|=ImGui::Checkbox("Damage trail",&p.trail);
            changed|=colour("Trail colour",p.trailColor);
            changed|=ImGui::Checkbox("Fade in and out",&p.fade);
            changed|=ImGui::Checkbox("Merge duplicate health bars",&opt.merge);
            if(ImGui::IsItemHovered())ImGui::SetTooltip("Also shows only the mech while Doryani and the mech overlap. Their stats stay separate.");
            changed|=ImGui::Checkbox("Refresh render positions each frame",&opt.live);
            changed|=ImGui::Checkbox("Predict motion between updates",&opt.predict);
            ImGui::TableNextColumn();ImGui::SeparatorText("Size and text");
            changed|=slider("Bar scale",opt.scale,65,200,"%d%%");
            changed|=ImGui::Checkbox("Scale with game resolution",&p.scaleResolution);
            changed|=slider("Text size",p.font,8,28);
            changed|=ImGui::Checkbox("Text shadow",&p.shadow);
            changed|=ImGui::Checkbox("Use model height",&p.autoHeight);
            ImGui::BeginDisabled(p.autoHeight);
            changed|=slider("Height above model",p.height,0,400,"%d");
            ImGui::EndDisabled();
            ImGui::SeparatorText("Culling Strike");
            changed|=ImGui::Checkbox("Show culling threshold",&p.cull);
            for(int i=0;i<4;++i)changed|=slider(names[i],p.threshold[i],0,100,"%d%%");
            changed|=colour("Cull colour",p.cullColor);ImGui::SameLine();
            if(ImGui::Button("Reset thresholds")){std::copy_n(defaults,4,p.threshold);changed=true;}
            ImGui::EndTable();
        }
        return changed;
    }
    bool exclusions(const Context* ctx) {
        bool changed=false;
        ImGui::TextWrapped("Hide a monster type across levels. Choose a nearby type or enter an exact metadata path.");
        ImGui::SetNextItemWidth(-110);
        ImGui::InputTextWithHint("##path","Metadata/Monsters/...",filter,sizeof(filter));
        ImGui::SameLine();
        if(ImGui::Button("Hide path") && filter[0]) {
            Entity entry{};entry.Path=winrt::to_hstring(filter).c_str();
            auto key=species(entry);
            if(!key.empty())profiles.hidden.insert(key);
            filter[0]=0;changed=true;
        }
        if(ImGui::BeginCombo("Nearby monsters","Select a type to hide")) {
            std::set<std::string> paths;
            if(ctx->Game.IsInGame())for(auto& e:ctx->Game.GetSnapshot(EntityType::Monster).Entities)
                if(eligible(e) && !e.Path.empty())paths.insert(species(e));
            for(auto& path:paths)if(!path.empty() && ImGui::Selectable(path.c_str())) {
                profiles.hidden.insert(path);changed=true;
            }
            if(paths.empty())ImGui::TextDisabled("No monsters nearby");
            ImGui::EndCombo();
        }
        ImGui::Separator();
        return removeRows(profiles.hidden)||changed;
    }
    void menu(const Context* ctx,const fs::path& dir) {
        bool changed=ImGui::Checkbox("Show health bars",&opt.enabled);
        ImGui::SameLine();ImGui::TextDisabled("%u drawn   %u overlapping",visible,overlaps);
        ImGui::SameLine();
        if(ImGui::Button("Reset all"))ImGui::OpenPopup("Reset display settings?");
        if(ImGui::BeginPopup("Reset display settings?")) {
            ImGui::TextWrapped("Restore defaults for all groups, lists, and display options?");
            if(ImGui::Button("Restore defaults")) {
                bool active=opt.enabled;
                opt=Options{};opt.enabled=active;profiles=Profiles{};changed=true;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();if(ImGui::Button("Cancel"))ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        if(ImGui::GetContentRegionAvail().x>380)ImGui::SameLine();
        int display=!opt.bar?0:opt.marker?2:1;
        ImGui::SetNextItemWidth(190);
        if(ImGui::Combo("Decay display",&display,"Off\0Separate bar\0Life bar threshold\0")) {
            opt.bar=display!=0;opt.marker=display==2;changed=true;
        }
        if(ImGui::IsItemHovered())ImGui::SetTooltip("All enemy groups. The threshold requires Life. Debuffs only hides both displays in game.");
        if(opt.showIcons())atlas.load(ctx->D3DDevice,dir);
        bool clicked=preview();
        if(ImGui::BeginTabBar("Health bar settings")) {
            if(ImGui::BeginTabItem("Appearance",nullptr,clicked?ImGuiTabItemFlags_SetSelected:0)) {changed|=appearance();ImGui::EndTabItem();}
            if(ImGui::BeginTabItem("Effects")) {
                atlas.load(ctx->D3DDevice,dir);
                changed|=effectMenu();
                ImGui::EndTabItem();
            }
            if(ImGui::BeginTabItem("Panels")) {
                auto& p=opt.panels;
                ImGui::TextUnformatted("Hide health bars, debuffs and Decay while these panels are open");
                changed|=ImGui::Checkbox("Ritual Favours",&p.ritual);
                changed|=ImGui::Checkbox("Personal and guild stash",&p.stash);
                changed|=ImGui::Checkbox("NPC vendor",&p.vendor);
                changed|=ImGui::Checkbox("Inventory only",&p.inventory);
                changed|=ImGui::Checkbox("Passive skill tree",&p.tree);
                changed|=ImGui::Checkbox("Atlas map and Atlas Skills",&p.atlas);
                ImGui::TextDisabled("DPS stays visible and updates until the game reports a pause.");
                ImGui::EndTabItem();
            }
            if(ImGui::BeginTabItem("Behaviour")) {changed|=behaviour();ImGui::EndTabItem();}
            char title[80];snprintf(title,sizeof(title),"Hidden monsters (%zu)###hidden",profiles.hidden.size());
            if(ImGui::BeginTabItem(title)){changed|=exclusions(ctx);ImGui::EndTabItem();}
            if(ImGui::BeginTabItem("Debuffs & Soulrend")) {
            changed|=slider("Icon size",opt.iconSize,12,48);
            changed|=slider("Icon spacing",opt.iconGap,0,20);
            changed|=ImGui::Checkbox("Debuffs only",&opt.debuffsOnly);
            changed|=ImGui::SliderInt("Debuff vertical offset",&opt.debuffOffset,-120,180,"%d px",ImGuiSliderFlags_AlwaysClamp);
            ImGui::TextDisabled("Positive moves icons up. Negative moves them down.");
            if(opt.showIcons())atlas.load(ctx->D3DDevice,dir);
            ImGui::TextDisabled(opt.debuffsOnly?"Sample only    /    line marks the enemy anchor":"Sample only    /    D = raw Decay stat 27463");
            Entity example{}; example.Rarity=2;example.CurrentHP=730;example.MaxHP=1000;
            example.CurrentES=40;example.MaxES=100;
            Status sample; sample.decay=(opt.coverage || opt.marker)?47:int(std::min(2.0e9f,.68f*opt.rate*opt.duration));
            sample.icons={{"withered",6,5,1},{"curse_chaos_weakness",1,3.8f,2},{"contagion",1,2.1f,3},{"hinder",1,1.3f,4}};
            auto p=ImGui::GetCursorScreenPos();
            float k=barScale();
            float cx=p.x+ImGui::GetContentRegionAvail().x/2;
            float topSpace=opt.iconSize+12+profiles.groups[2].height+std::max(0,opt.debuffOffset);
            float anchor=p.y+topSpace*k;
            auto drawList=ImGui::GetWindowDrawList();
            if(opt.debuffsOnly)drawList->AddLine({cx-35*k,anchor},{cx+35*k,anchor},IM_COL32(140,140,140,180));
            paint(drawList,example,sample,cx,anchor,k,false);
            ImGui::Dummy({1,(topSpace+profiles.font+24+std::max(0,-opt.debuffOffset))*k});
            ImGui::BeginDisabled(opt.debuffsOnly);
            if(opt.bar && !opt.debuffsOnly) {
                if(opt.marker)ImGui::TextWrapped("Purple marks estimated stored damage as a fraction of maximum life. Enable Life for each group that should show it.");
                else changed|=ImGui::Checkbox("Estimate stored damage / remaining HP",&opt.coverage);
                if(opt.coverage || opt.marker) {
                    ImGui::TextWrapped("~ Estimated Decay bonus only. Bright purple covers current HP. Gold estimates one debuff can cover HP with no shield. Target modifiers and temporary buffs require manual calibration.");
                    if(ImGui::Button("Normal estimate")) {opt.damagePerPoint=10.5674f;changed=true;}
                    ImGui::SameLine();
                    if(ImGui::Button("10 Demonflame estimate")) {opt.damagePerPoint=13.7248f;changed=true;}
                    changed|=ImGui::InputFloat("Bonus damage / Decay",&opt.damagePerPoint,0,0,"%.4f");
                    changed|=ImGui::InputFloat("Target multiplier",&opt.targetFactor,0,0,"%.3f");
                    opt.damagePerPoint=std::isfinite(opt.damagePerPoint)?std::clamp(opt.damagePerPoint,.001f,100000.f):10.5674f;
                    opt.targetFactor=std::isfinite(opt.targetFactor)?std::clamp(opt.targetFactor,0.f,10.f):1.f;
                    changed|=ImGui::SliderInt("Safety margin",&opt.margin,0,90,"%d%%",ImGuiSliderFlags_AlwaysClamp);
                }
                ImGui::Text("%s   %.1f Decay/s x %.3f s = %.1f per application",
                    opt.calibrated?"Measured":"~ Estimate",opt.rate,opt.duration,opt.rate*opt.duration);
                if(ImGui::TreeNode("Soulrend calibration")) {
                    ImGui::TextWrapped("Duration mode and the gold estimate use one application. Use a clean recording below to measure your rate.");
                    bool edited=ImGui::InputFloat("Decay per second",&opt.rate,0,0,"%.2f");
                    edited|=ImGui::InputFloat("Debuff seconds",&opt.duration,0,0,"%.3f");
                    if(edited) {
                        opt.rate=std::isfinite(opt.rate)?std::clamp(opt.rate,1.f,1e8f):2115.2f;
                        opt.duration=std::isfinite(opt.duration)?std::clamp(opt.duration,.01f,59.f):1.591f;
                        opt.calibrated=false; changed=true;
                    }
                    ImGui::TreePop();
                }
            }
            ImGui::EndDisabled();
            if(opt.showIcons() && !atlas.view)ImGui::TextDisabled("Using letter labels until the local icon atlas is available.");
            if(!opt.debuffsOnly) {
                changed|=ImGui::Checkbox("Debuff icons",&opt.icons); ImGui::SameLine();
                changed|=ImGui::Checkbox("Decay value",&opt.decay); ImGui::SameLine();
                changed|=ImGui::Checkbox("Show entity IDs",&opt.ids);
            }
            changed|=ImGui::Checkbox("Timers",&opt.timers);
            changed|=slider("Max icons",opt.limit,1,8,"%d");
            ImGui::EndTabItem();
            }
            if(ImGui::BeginTabItem("DPS")) {
                changed|=ImGui::Checkbox("Show DPS",&opt.showDps);
                ImGui::TextWrapped("Average enemy life and shield lost per second. Longer windows smooth out bursts. Includes damage from other sources. Duplicate monsters count once. Turning this off stops tracking.");
                ImGui::BeginDisabled(!opt.showDps);
                changed|=slider("Averaging window",opt.dpsSeconds,1,10,"%d s");
                float interval=opt.dpsTenths*.1f;
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x*.51f);
                if(ImGui::SliderFloat("Display interval",&interval,.1f,1.f,"%.1f s",ImGuiSliderFlags_AlwaysClamp)) {
                    opt.dpsTenths=std::clamp(int(std::round(interval*10)),1,10);
                    changed=true;
                }
                changed|=slider("Idle delay",opt.dpsIdleSeconds,1,10,"%d s");
                ImGui::TextDisabled("After this long without damage, the last active DPS appears in red.");
                ImGui::EndDisabled();
                ImGui::Separator();
                changed|=ImGui::Checkbox("Show time to kill (TTK)",&opt.showTtk);
                ImGui::BeginDisabled(!opt.showTtk);
                static constexpr const char* rarities[]={"Normal","Magic","Rare","Unique"};
                for(int i=0;i<4;++i) {
                    if(i)ImGui::SameLine();
                    ImGui::PushID(i);
                    bool on=opt.ttkRarities>>i&1;
                    if(ImGui::Checkbox(rarities[i],&on)){opt.ttkRarities^=1<<i;changed=true;}
                    ImGui::PopID();
                }
                ImGui::TextWrapped("Time from the first damage to the death of the last killed enemy of the ticked rarities. Phases without damage count, a paused game does not. Point at the line in game for name, rarity and map.");
                ImGui::EndDisabled();
                ImGui::Separator();
                ImGui::BeginDisabled(!opt.showDps && !opt.showTtk);
                changed|=slider("From right",opt.right,0,6000);
                changed|=slider("From bottom",opt.bottom,0,1440);
                changed|=slider("Number size",opt.dpsFont,10,48);
                ImGui::TextDisabled("Distances scale with screen height from 1440p.");
                if(ImGui::Button("Reset position")){opt.right=580;opt.bottom=176;changed=true;}
                ImGui::EndDisabled();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        if(changed)settings(dir,true);
        ImGui::Separator();
    }
};
} // namespace bars

