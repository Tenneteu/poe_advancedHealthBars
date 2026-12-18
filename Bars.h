#pragma once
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
struct Atlas {
    ID3D11Device* attempted=nullptr;
    ComPtr<ID3D11ShaderResourceView> view;
    std::unordered_map<std::string,int> cells;
    unsigned w=0,h=0;
    void load(void* raw,fs::path dir) {
        auto device=static_cast<ID3D11Device*>(raw);
        if(!device || attempted==device) return;
        attempted=device; view.Reset(); cells.clear();
        struct Apartment {
            HRESULT hr=RoInitialize(RO_INIT_MULTITHREADED);
            ~Apartment(){if(SUCCEEDED(hr))RoUninitialize();}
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
                if(cell>=0 && cell<w*h/4096 && obj.GetNamedString(L"tab",L"")==L"debuff")
                    cells.emplace(winrt::to_string(obj.GetNamedString(L"id")),int(cell));
            }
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
struct Status {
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
inline bool eligible(const Entity& e) {
    return e.IsValid && e.Id && e.EntityType==EntityType::Monster && e.CurrentHP>0 &&
        e.MaxHP>0 && !e.IsSleeping && e.EntityState!=EntityState::MonsterFriendly &&
        e.EntityState!=EntityState::PinnacleBossHidden && e.EntityState!=EntityState::Useless;
}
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
struct Options {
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
    bool bar=true, calibrated=false;
    float rate=2115.2f,duration=1.591f;
    float fill(int amount) const {
        return std::clamp(amount/(rate*duration),0.f,1.f);
    }
    bool enabled=false, icons=true, timers=true, decay=true, ids=false,damaged=false,merge=true;
    bool live=true,predict=true;
    bool debuffsOnly=false;
    int debuffOffset=0;
    bool showIcons() const { return debuffsOnly || icons; }
    bool needDecay() const { return !debuffsOnly && (bar || decay); }
    int scale=100,offset=8,limit=5;
};
struct Overlay {
    Options opt;
    Atlas atlas;
    std::unordered_map<uint32_t,Status> cache;
    std::unordered_map<uint32_t,TargetHint> hints;
    void clear() { cache.clear(); hints.clear(); visible=overlaps=0; }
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
            }
        }
    }
    static void label(ImDrawList* dl,float x,float y,float size,ImU32 color,const char* text) {
        auto font=ImGui::GetFont();
        float half=font->CalcTextSizeA(size,10000,0,text).x*.5f;
        x=std::round(x-half); y=std::round(y-size*.5f);
        dl->AddText(font,size,{x+1,y+1},0xff000000,text);
        dl->AddText(font,size,{x,y},color,text);
    }
    void paint(ImDrawList* dl,const Entity& e,const Status& s,float x,float y,float k,bool selected) {
        constexpr float widths[]={60,76,100,128},heights[]={5,6,7,9};
        constexpr ImU32 frames[]={IM_COL32(97,74,72,255),IM_COL32(114,159,253,255),
            IM_COL32(251,218,101,255),IM_COL32(246,131,55,255)};
        constexpr ImU32 ink=IM_COL32(8,7,13,249),lavender=IM_COL32(224,175,255,255);
        int r=std::clamp(e.Rarity,0,3);
        float w=std::round(widths[r]*k),h=std::max(3.f,std::round(heights[r]*k));
        float l=std::round(x-w/2),right=l+w,top=std::round(y)-h;
        char text[96];
        if(opt.debuffsOnly) {
            if(s.icons.empty()) return;
            top=std::round(y);
        } else {
            float life=std::clamp(float(e.CurrentHP)/std::max(1,e.MaxHP),0.f,1.f);
            float edge=l+std::max(1.f,std::round(w*life));
            dl->AddRectFilled({l-2,top-2},{right+2,top+h+2},ink);
            dl->AddRectFilled({l,top},{right,top+h},IM_COL32(44,23,31,255));
            ImU32 bright=IM_COL32(250,91,72,255),dark=IM_COL32(166,28,34,255);
            dl->AddRectFilledMultiColor({l,top},{edge,top+h},bright,bright,dark,dark);
            dl->AddRect({l-1,top-1},{right+1,top+h+1},selected?IM_COL32_WHITE:frames[r]);
            if(e.MaxES>0 && e.CurrentES>0) {
                float end=l+w*std::clamp(float(e.CurrentES)/e.MaxES,0.f,1.f);
                dl->AddRectFilled({l-1,top-6*k},{right+1,top-1},ink);
                dl->AddRectFilled({l,top-5*k},{end,top-2*k},IM_COL32(91,204,255,255));
                top-=5*k;
            }
            if(opt.bar && (s.decay>=0 || s.tracker)) {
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
            if(opt.ids || selected || r>=2) {
                std::string tag;
                if(opt.ids || selected) tag="#"+std::to_string(e.Id)+"  ";
                if(r>=2) tag+=std::to_string(int(std::ceil(life*100)))+"%";
                label(dl,x,y+8*k,12*k,IM_COL32_WHITE,tag.c_str());
            }
        }
        float icon=std::round(22*k),gap=std::max(2.f,std::round(2*k));
        int n=opt.showIcons() ? std::min(int(s.icons.size()),opt.limit) : 0;
        bool badge=!opt.debuffsOnly && opt.decay && (s.decay>=0 || s.tracker);
        float badgeW=0;
        if(badge) {
            if(s.decay>=0) snprintf(text,sizeof(text),"D %d",s.decay);
            else strcpy_s(text,"D ?");
            badgeW=ImGui::GetFont()->CalcTextSizeA(13*k,10000,0,text).x+10*k;
        }
        float left=std::round(x-(n*(icon+gap)-(n&&!badge?gap:0)+badgeW)/2);
        float bottom=top-(4+opt.debuffOffset)*k,up=bottom-icon;
        if(badge) {
            dl->AddRectFilled({left,up},{left+badgeW,bottom},IM_COL32(38,15,55,250),2);
            dl->AddRect({left,up},{left+badgeW,bottom},IM_COL32(176,106,231,255),2);
            label(dl,left+badgeW/2,up+icon/2,13*k,lavender,text);
            left+=badgeW+gap;
        }
        for(int i=0;i<n;++i,left+=icon+gap) {
            auto& b=s.icons[i];
            dl->AddRectFilled({left-1,up-1},{left+icon+1,bottom+1},ink);
            auto it=atlas.cells.find(b.name);
            bool image=atlas.view && it!=atlas.cells.end();
            if(image) {
                unsigned col=it->second%(atlas.w/64),row=it->second/(atlas.w/64);
                dl->AddImage((ImTextureID)(uintptr_t)atlas.view.Get(),{left,up},{left+icon,bottom},
                   {(64*col+0.5f)/atlas.w,(64*row+0.5f)/atlas.h},{(64*col+63.5f)/atlas.w,(64*row+63.5f)/atlas.h});
            } else {
                const char* names[]={"SR","W","Ds","C","H","?"};
                label(dl,left+icon/2,up+6*k,11*k,lavender,names[b.rank]);
            }
            bool stack=b.count>1 || b.name=="withered";
            if(stack || (opt.timers && b.seconds>0)) {
                if(stack) snprintf(text,sizeof(text),"%d",b.count);
                else snprintf(text,sizeof(text),b.seconds<10?"%.1f":"%.0f",b.seconds);
                dl->AddRectFilled({left,bottom-11*k},{left+icon,bottom},IM_COL32(4,3,9,175));
                label(dl,left+icon/2,bottom-5.8f*k,11*k,IM_COL32_WHITE,text);
            }
            dl->AddRect({left,up},{left+icon,bottom},b.rank==0?lavender:IM_COL32(169,146,115,245));
        }
    }
    void draw(const Context* ctx,const fs::path& dir,uint32_t selected) {
        visible=overlaps=0;
        if(!opt.enabled || !ctx->Game.IsInGame() || ctx->Game.IsTownOrHideout()) { clear(); return; }
        if(opt.showIcons()) atlas.load(ctx->D3DDevice,dir);
        auto snap=ctx->Game.GetSnapshot(EntityType::Monster);
        if(snap.IsTown || snap.IsHideout){clear();return;}
        if(snap.AreaChangeCounter!=area){clear();area=snap.AreaChangeCounter;}
        auto now=Clock::now();
        ++frame;
        auto viewport=ImGui::GetMainViewport();
        float k=opt.scale*.01f*std::clamp(viewport->Size.y/1080.f,.85f,1.6f);
        struct Item { const Entity* e; float x,y; };
        std::vector<Item> list;
        std::map<decltype(groupKey(snap.Player)),size_t> groups;
        std::unordered_set<uint32_t> ids;
        for(auto& e:snap.Entities) {
            if(!eligible(e) || !positioned(e) || !ids.insert(e.Id).second)continue;
            if(opt.damaged && e.CurrentHP>=e.MaxHP && e.Id!=selected) continue;
            float x=0,y=0;
            float height=std::isfinite(e.ModelBoundsZ)?std::min(400.f,std::abs(e.ModelBoundsZ)):0.f;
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
            Item item{&e,x,y-opt.offset*k};
            if(opt.merge) {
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
                float height=std::isfinite(e.ModelBoundsZ)?std::min(400.f,std::abs(e.ModelBoundsZ)):0.f;
                if(r.Valid && std::isfinite(r.WorldX) && std::isfinite(r.WorldY) && std::isfinite(r.WorldZ) &&
                   ctx->Render.WorldToScreen(r.WorldX,r.WorldY,r.WorldZ+height,x,y) &&
                   std::isfinite(x) && std::isfinite(y) && std::hypot(x-item.x,y-opt.offset*k-item.y)<300*k) {
                    item.x=x; item.y=y-opt.offset*k;
                }
            }
            if(opt.predict)state.motion.update(item.x,item.y,now);
            else state.motion={};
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
                    if(opt.needDecay() && comp.Stats && (s.tracker || e.Id==selected || !comp.Buffs))
                        for(auto& st:ctx->Components.EnumerateStats(comp.Stats))
                            if(st.Key==decayKey && st.Source==StatSource::Items) s.decay=st.Value;
                }
            }
            if(opt.debuffsOnly && s.icons.empty())continue;
            paint(dl,e,s,viewport->Pos.x+item.x,viewport->Pos.y+item.y,k,e.Id==selected);
            ++visible;
        }
        std::erase_if(cache,[&](auto& pair){return pair.second.seen!=frame;});
    }
    void menu(const Context* ctx,const fs::path& dir) {
        bool changed=ImGui::Checkbox("Custom enemy health bars",&opt.enabled);
        ImGui::SameLine();
        ImGui::TextDisabled("%u drawn   %u overlapping",visible,overlaps);
        if(ImGui::CollapsingHeader("Health bar settings and sample",ImGuiTreeNodeFlags_DefaultOpen)) {
            changed|=ImGui::Checkbox("Debuffs only",&opt.debuffsOnly);
            changed|=ImGui::SliderInt("Debuff vertical offset",&opt.debuffOffset,-120,180,"%d px",ImGuiSliderFlags_AlwaysClamp);
            ImGui::TextDisabled("Positive moves icons up. Negative moves them down.");
            if(opt.showIcons())atlas.load(ctx->D3DDevice,dir);
            ImGui::TextDisabled(opt.debuffsOnly?"Sample only    /    line marks the enemy anchor":"Sample only    /    D = raw Decay stat 27463");
            Entity example{}; example.Rarity=2;example.CurrentHP=730;example.MaxHP=1000;
            example.CurrentES=40;example.MaxES=100;
            Status sample; sample.decay=opt.coverage?47:int(.68f*opt.rate*opt.duration);
            sample.icons={{"withered",6,5,1},{"curse_chaos_weakness",1,3.8f,2},{"contagion",1,2.1f,3},{"hinder",1,1.3f,4}};
            auto p=ImGui::GetCursorScreenPos();
            float k=opt.scale*.01f;
            float cx=p.x+ImGui::GetContentRegionAvail().x/2;
            float anchor=p.y+(46+std::max(0,opt.debuffOffset))*k;
            auto drawList=ImGui::GetWindowDrawList();
            if(opt.debuffsOnly)drawList->AddLine({cx-35*k,anchor},{cx+35*k,anchor},IM_COL32(140,140,140,180));
            paint(drawList,example,sample,cx,anchor,k,false);
            ImGui::Dummy({1,(78+std::abs(opt.debuffOffset))*k});
            ImGui::BeginDisabled(opt.debuffsOnly);
            changed|=ImGui::Checkbox("Purple Soulrend bar",&opt.bar);
            if(opt.bar && !opt.debuffsOnly) {
                changed|=ImGui::Checkbox("Estimate stored damage / remaining HP",&opt.coverage);
                if(opt.coverage) {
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
            changed|=ImGui::Checkbox("Merge duplicate health bars",&opt.merge);
            changed|=ImGui::Checkbox("Refresh render positions each frame",&opt.live);
            changed|=ImGui::Checkbox("Predict motion between updates",&opt.predict);
            changed|=ImGui::Checkbox("Damaged only",&opt.damaged);
            changed|=ImGui::SliderInt("Scale",&opt.scale,65,200,"%d%%",ImGuiSliderFlags_AlwaysClamp);
            changed|=ImGui::SliderInt("Vertical offset",&opt.offset,-120,180,"%d px",ImGuiSliderFlags_AlwaysClamp);
            changed|=ImGui::SliderInt("Max icons",&opt.limit,1,8,"%d",ImGuiSliderFlags_AlwaysClamp);
        }
        if(changed)settings(dir,true);
        ImGui::Separator();
    }
};
} // namespace bars

