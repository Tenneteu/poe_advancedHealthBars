#include <algorithm>
#include <chrono>
#include <fstream>
#include <sstream>
#include <cmath>
#include <cctype>
#include "plugin_sdk/PluginSDK.h"
#include "imgui/imgui.h"

using namespace PluginSDK;
using Clock = std::chrono::steady_clock;
#include "Bars.h"
using Key = std::pair<int,int>;
struct Reading {
    int first, low, high, last, changes;
    void update(int v) {
        low=std::min(low,v); high=std::max(high,v);
        changes += last!=v; last=v;
    }
};
static std::string clean(std::string s) {
    for(char& c:s) if((unsigned char)c<32) c=' ';
    if(!s.empty() && std::string("=+-@").find(s.front())!=std::string::npos) s.insert(0,"'");
    return s;
}
static std::string normalized(std::string s) {
    std::string r;
    for(unsigned char c:s) if(c>=128 || std::isalnum(c)) r+=char(std::tolower(c));
    return r;
}
struct Candidate { uint32_t id; int hp,maxhp,rarity; float distance,x,y; std::string name,flags; };
struct Probe final: Plugin {
    bool bossRun=false;
    char bossName[128]{};
    std::string uiData;
    int uiCount=0;
    void sampleBossUi(const Snapshot& snap) {
        const auto& ui=ctx()->Ui;
        std::vector<std::pair<uintptr_t,std::string>> nodes;
        std::unordered_set<uintptr_t> seen;
        auto add=[&](uintptr_t addr,std::string path){
            if(addr && nodes.size()<96 && seen.insert(addr).second)nodes.emplace_back(addr,std::move(path));
        };
        // Refresh from visible roots each sample. No UI addresses survive the frame.
        auto search=[&](const char* text,UiMatchKind kind){
            int index=0;
            for(auto addr:ui.FindElements(0,text,kind,20,true,12)) {
                std::string path=std::string(kind==UiMatchKind::StringId?"title":"boss")+std::to_string(index++);
                add(addr,path);
                if(kind==UiMatchKind::StringId) {
                    auto parent=ui.Read(addr).ParentAddress;
                    if(parent && ui.IsVisible(parent))add(parent,path+"/parent");
                }
            }
        };
        if(*bossName)search(bossName,UiMatchKind::StringId);
        search("boss",UiMatchKind::ControlNamePrefix);
        // Fallback for unnamed bars. Restrict discovery to the upper centre of the game.
        if(nodes.empty() && snap.ScreenWidth>0 && snap.ScreenHeight>0) {
            std::vector<uintptr_t> queue;
            if(auto root=ui.GetGameUiRoot())queue.push_back(root);
            for(size_t i=0;i<queue.size() && queue.size()<512;++i) {
                for(auto child:ui.GetChildren(queue[i])) {
                    if(child && ui.IsVisible(child))queue.push_back(child);
                    if(queue.size()>=512)break;
                }
            }
            auto rects=ui.ComputeScreenRects(queue);
            for(size_t i=0;i<rects.size();++i) {
                auto r=rects[i];
                if(r.ok && r.y>=-5 && r.y<snap.ScreenHeight*.12f && r.h>0 && r.h<snap.ScreenHeight*.12f &&
                   r.w>snap.ScreenWidth*.055f && r.w<snap.ScreenWidth*.65f &&
                   std::abs(r.x+r.w/2-snap.ScreenWidth*.5f)<snap.ScreenWidth*.21f)
                    add(queue[i],"top"+std::to_string(i));
            }
        }
        std::ostringstream out;
        out.imbue(std::locale::classic());
        uiCount=0;
        auto prefix=[&](){out<<elapsed<<'\t'<<snap.ScreenWidth<<'\t'<<snap.ScreenHeight<<'\t'<<snap.IsPaused<<'\t';};
        for(size_t i=0;i<nodes.size();++i) {
            auto [addr,path]=nodes[i];
            float x=0,y=0,w=0,h=0;
            bool valid=ui.ComputeScreenRect(addr,x,y,w,h);
            prefix();
            out<<path<<'\t'<<clean(ui.GetControlName(addr).substr(0,96))<<'\t'
               <<clean(ui.GetText(addr).substr(0,128))<<'\t'<<valid<<'\t'<<x<<'\t'<<y<<'\t'<<w<<'\t'<<h<<'\n';
            ++uiCount;
            if(std::count(path.begin(),path.end(),'/')>=5 || nodes.size()>=96)continue;
            int k=0;
            for(auto child:ui.GetChildren(addr)) {
                if(child && ui.IsVisible(child))add(child,path+"/"+std::to_string(k));
                if(++k>=64)break;
            }
        }
        if(!uiCount){prefix();out<<"no_match\n";}
        uiData+=out.str();
    }
    bool groupMode=false,groupRun=false;
    std::set<uint32_t> roster;
    std::string groupSummary;
    uint32_t candidate=0;
    int lostFrames=0;
    bars::Overlay overlay;
    bars::Meter meter;
    int currentPool=-1;
    void OnEnable(bool) override { overlay.settings(DirectoryPath(),false); }
    const char* GetName() const override { return "Advanced Health Bars"; }
    std::vector<Candidate> targets;
    std::vector<std::string> names;
    std::vector<Buff> effects;
    std::vector<std::string> skillRows;
    std::map<Key,Reading> ranges;
    std::string data, state="Choose a target or capture skills alone.", saved;
    std::string filter="soulrend";
    uint64_t area=0;
    uint32_t id=0;
    bool running=false, hud=true, owned=false;
    int hp=0,es=0,count=0,stats=0,matched=0;
    long long elapsed=0;
    Clock::time_point start{},next{},refresh{};
    void scan() {
        targets.clear(); names.clear();
        if(!ctx()->Game.IsInGame()) return;
        auto snap=ctx()->Game.GetSnapshot(EntityType::Monster);
        area=snap.AreaChangeCounter;
        const auto& p=snap.Player;
        if(p.Components.Actor) for(auto& skill:ctx()->Components.EnumerateActiveSkills(p.Components.Actor))
            names.push_back(skill.Name);
        for(auto& e:snap.Entities) {
            if(!e.IsValid || !e.Id || e.CurrentHP<=0 || e.EntityState==EntityState::MonsterFriendly) continue;
            float d=std::hypot(e.GridPositionX-p.GridPositionX,e.GridPositionY-p.GridPositionY);
            if(std::isfinite(d)) targets.push_back({e.Id,e.CurrentHP,e.MaxHP,e.Rarity,d,e.GridPositionX,e.GridPositionY,
                winrt::to_string(winrt::hstring(std::filesystem::path(e.Path).filename().wstring())),e.IsSleeping?"Sleeping":""});
        }
        std::sort(targets.begin(),targets.end(),[](auto& a,auto& b){return a.distance==b.distance?a.id<b.id:a.distance<b.distance;});
        std::set<uint32_t> seen;
        std::erase_if(targets,[&](auto& t){return !seen.insert(t.id).second;});
        if(targets.size()>20) targets.resize(20);
        for(auto& t:targets) if(auto e=ctx()->Entities.FindById(t.id); e && e->Components.Targetable) {
            auto a=ctx()->Components.ReadTargetable(e->Components.Targetable);
            if(a.Valid)t.flags+=a.HiddenFromPlayer?" Hidden":a.IsTargetedByPlayer?" Targeted":a.IsTargetable?" Targetable":" Untargetable";
        }
    }
    void stop(const char* reason) {
        if(owned) ctx()->Entities.Unwatch(id);
        owned=running=false; state=reason;
    }
    void OnDisable() override { stop("Disabled"); overlay.clear(); overlay.atlas={}; }
    void begin(uint32_t target,bool boss=false) {
        if(running || !data.empty()) return;
        if(!ctx()->Game.IsInGame() || ctx()->Game.GetAreaChangeCounter()!=area) {
            state="Area changed. Refresh the list."; return;
        }
        id=target;
        meter={}; currentPool=-1;
        bossRun=boss;
        groupRun=bossRun || (groupMode && id);
        uiCount=0;
        uiData=bossRun?"ms\twidth\theight\tpaused\tpath\tcontrol\ttext\trect_valid\tx\ty\tw\th\n":"";
        roster.clear();groupSummary.clear();candidate=0;lostFrames=0;
        owned=id && !groupRun && !ctx()->Entities.IsWatched(id);
        if(owned) ctx()->Entities.Watch(id);
        count=stats=matched=hp=es=0; elapsed=0;
        ranges.clear(); effects.clear(); skillRows.clear(); saved.clear();
        data="ms\ttarget\thp\tes\ttype\tname_or_source\tset_or_instance\tstat_id\traw_value\tcharges\teffectiveness\tleft_s\ttotal_s\tsource_entity\n";
        start=next=Clock::now(); running=true; state="Recording";
        if(groupRun) {
            data="ms\tanchor\tid\tpresent\tpreferred\teligible\tpath\tsubtype\tstate\treaction\trarity\tsleeping\tgrid_x\tgrid_y\tworld_x\tworld_y\tworld_z\theight\thp\tmax_hp\tes\tmax_es\tflags_valid\ttargetable\thighlightable\ttargeted\thidden\tlife_group\tbuff_group\tstats_group\trender_group\ttarget_group\tdecay\teffects\n";
            tick(start);
        }
    }
    void sampleGroup() {
        auto snap=ctx()->Game.GetSnapshot(EntityType::Monster);
        if(snap.AreaChangeCounter!=area) return stop("Area changed");
        std::map<uint32_t,const Entity*> byId;
        for(auto& e:snap.Entities) if(e.Id && e.IsValid) byId.emplace(e.Id,&e);
        if(bossRun) {
            sampleBossUi(snap);
            for(auto& [key,ptr]:byId) {
                auto& e=*ptr;
                if(e.EntityState==EntityState::MonsterFriendly || !bars::positioned(e))continue;
                if(e.Rarity!=3 && e.EntitySubtype!=EntitySubtype::PinnacleBoss)continue;
                if(std::hypot(e.GridPositionX-snap.Player.GridPositionX,e.GridPositionY-snap.Player.GridPositionY)<=250)
                    roster.insert(key);
            }
        } else if(roster.empty()) {
            if(!byId.contains(id)) return stop("Target lost before first sample");
            auto& anchor=*byId.at(id);
            roster.insert(id);
            for(auto& [key,ptr]:byId) {
                auto& e=*ptr;
                if(key==id || e.EntityState==EntityState::MonsterFriendly || !bars::positioned(e)) continue;
                bool nearby=std::hypot(e.GridPositionX-anchor.GridPositionX,e.GridPositionY-anchor.GridPositionY)<=1.f;
                bool sameWorld=e.WorldX==anchor.WorldX && e.WorldY==anchor.WorldY && e.WorldZ==anchor.WorldZ;
                if(nearby && ((e.Path==anchor.Path && e.MaxHP==anchor.MaxHP) || sameWorld))roster.insert(key);
            }
        }
        // Normal groups freeze at acquisition. Boss runs also retain new phase IDs.
        // Per-snapshot aliases preserve equality without storing host addresses.
        std::map<uintptr_t,int> aliases;
        auto alias=[&](uintptr_t address){
            if(!address)return 0;
            return aliases.try_emplace(address,int(aliases.size())+1).first->second;
        };
        std::map<uint32_t,Targetable> flags;
        std::ostringstream stream,summary;
        stream.imbue(std::locale::classic()); stream.precision(9);
        int alive=0;
        candidate=0;
        for(auto key:roster) if(byId.contains(key)) {
            const auto& e=*byId.at(key);
            if(e.CurrentHP>0)++alive;
            auto& a=flags[key];
            if(e.Components.Targetable)a=ctx()->Components.ReadTargetable(e.Components.Targetable);
            if(!bars::eligible(e) || (a.Valid && a.HiddenFromPlayer))continue;
            if(!bossRun && (!candidate || bars::priority(e,a)>bars::priority(*byId.at(candidate),flags.at(candidate)))) candidate=key;
        }
        for(auto key:roster) {
            stream<<elapsed<<'\t'<<id<<'\t'<<key<<'\t';
            if(!byId.contains(key)){stream<<"0\n";summary<<"#"<<key<<"   missing\n";continue;}
            auto& e=*byId.at(key); auto& a=flags.at(key); auto& c=e.Components;
            int pool=-1;
            if(c.Stats) for(auto& st:ctx()->Components.EnumerateStats(c.Stats))
                if(st.Key==bars::decayKey && st.Source==StatSource::Items)pool=st.Value;
            if(key==id){hp=e.CurrentHP;es=e.CurrentES;}
            stream<<"1\t"<<(key==candidate)<<'\t'<<(bars::eligible(e)&&!(a.Valid&&a.HiddenFromPlayer))<<'\t'
                <<clean(winrt::to_string(winrt::hstring(e.Path)))<<'\t'<<int(e.EntitySubtype)<<'\t'<<int(e.EntityState)
                <<'\t'<<e.Reaction<<'\t'<<e.Rarity<<'\t'<<e.IsSleeping<<'\t'<<e.GridPositionX<<'\t'<<e.GridPositionY
                <<'\t'<<e.WorldX<<'\t'<<e.WorldY<<'\t'<<e.WorldZ<<'\t'<<e.ModelBoundsZ<<'\t'<<e.CurrentHP
                <<'\t'<<e.MaxHP<<'\t'<<e.CurrentES<<'\t'<<e.MaxES<<'\t'<<a.Valid<<'\t'<<a.IsTargetable
                <<'\t'<<a.IsHighlightable<<'\t'<<a.IsTargetedByPlayer<<'\t'<<a.HiddenFromPlayer
                <<'\t'<<alias(c.Life)<<'\t'<<alias(c.Buffs)<<'\t'<<alias(c.Stats)<<'\t'<<alias(c.Render)
                <<'\t'<<alias(c.Targetable)<<'\t';
            if(pool>=0) stream<<pool;
            stream<<'\t';
            if(c.Buffs) for(auto& b:ctx()->Components.EnumerateBuffs(c.Buffs))
                stream<<clean(b.Name)<<':'<<b.Charges<<':'<<b.Effectiveness<<':'<<b.TimeLeft<<':'<<b.SourceEntityId<<';';
            stream<<'\n';
            summary<<(key==candidate?"* ":"  ")<<"#"<<key<<"  HP "<<e.CurrentHP<<"  ES "<<e.CurrentES
                <<"  D "<<(pool>=0?std::to_string(pool):"-")
                <<(!a.Valid?"  unknown":a.HiddenFromPlayer?"  hidden":a.IsTargetedByPlayer?"  targeted":a.IsTargetable?"  targetable":"  untargetable")<<'\n';
        }
        groupSummary=summary.str();
        auto chunk=stream.str();
        if(data.size()+uiData.size()+chunk.size()>32*1024*1024)return stop("32 MiB limit reached");
        data+=chunk;++count;
        lostFrames=alive?0:lostFrames+1;
        if(!bossRun && lostFrames>=3)stop("Group gone");
    }
    void tick(Clock::time_point now) {
        if(!running || now<next) return;
        next=now+std::chrono::milliseconds(bossRun?200:groupRun?100:id?25:100);
        elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-start).count();
        if(elapsed>=(bossRun?90000:45000)) return stop(bossRun?"90 seconds complete":"45 seconds complete");
        if(!ctx()->Game.IsInGame() || area!=ctx()->Game.GetAreaChangeCounter()) return stop("Area changed");
        if(groupRun)return sampleGroup();
        ComponentAddresses comp{};
        if(id) {
            auto enemy=ctx()->Entities.FindById(id);
            if(!enemy || !enemy->IsValid || enemy->EntityType!=EntityType::Monster ||
               enemy->EntityState==EntityState::MonsterFriendly) return stop("Target lost");
            hp=enemy->CurrentHP; es=enemy->CurrentES; comp=enemy->Components;
            if(auto w=ctx()->Entities.GetWatchedComponents(id)) {
                if(w->Buffs) comp.Buffs=w->Buffs;
                if(w->Stats) comp.Stats=w->Stats;
            }
        }
        auto p=ctx()->Entities.GetPlayer();
        std::ostringstream stream;
        stream.imbue(std::locale::classic());
        auto row=[&](const char* kind)->std::ostream& {
            return stream<<elapsed<<'\t'<<id<<'\t'<<hp<<'\t'<<es<<'\t'<<kind<<'\t';
        };
        auto& api=ctx()->Components;
        effects.clear(); stats=0; matched=0; skillRows.clear();
        if(id) {
            currentPool=-1;
            if(comp.Buffs) effects=api.EnumerateBuffs(comp.Buffs);
            else row("missing")<<"Buffs\n";
            int i=0;
            for(auto& b:effects)
                row("effect")<<clean(b.Name)<<'\t'<<i++<<"\t\t\t"<<b.Charges<<'\t'<<b.Effectiveness
                    <<'\t'<<b.TimeLeft<<'\t'<<b.TotalTime<<'\t'<<b.SourceEntityId<<'\n';
            if(comp.Stats) {
                for(auto& s:api.EnumerateStats(comp.Stats)) {
                    ++stats;
                    int source=int(s.Source);
                    if(source==int(StatSource::Items) && s.Key==bars::decayKey) currentPool=s.Value;
                    row("enemy")<<source<<"\t\t"<<s.Key<<'\t'<<s.Value<<'\n';
                    int v=s.Value;
                    ranges.try_emplace(Key{source,s.Key},Reading{v,v,v,v,0}).first->second.update(v);
                }
            } else row("missing")<<"Stats\n";
            meter.sample(currentPool,effects,p.Id);
        }
        if(p.Components.Buffs) {
            int n=0;
            for(auto& b:api.EnumerateBuffs(p.Components.Buffs))
                row("player_effect")<<clean(b.Name)<<'\t'<<n++<<"\t\t\t"<<b.Charges<<'\t'<<b.Effectiveness
                    <<'\t'<<b.TimeLeft<<'\t'<<b.TotalTime<<'\t'<<b.SourceEntityId<<'\n';
        } else row("missing")<<"PlayerBuffs\n";
        if(!p.Components.Actor) row("missing")<<"Actor\n";
        else {
            int index=0;
            for(auto& skill:api.EnumerateActiveSkills(p.Components.Actor)) {
                ++index;
                auto name=normalized(skill.Name);
                if(filter=="soulrend" ? name.find(filter)==std::string::npos : name!=filter) continue;
                ++matched;
                auto label=clean(skill.Name)+"#"+std::to_string(index)+"@slot"+std::to_string(skill.SkillSlotIndex);
                auto values=skill.SkillDetailsAddr ? api.EnumerateSkillStats(skill.SkillDetailsAddr)
                                                  : std::vector<ComponentsService::SkillStatEntry>{};
                row("skill_rows")<<label<<"\t\t\t"<<values.size()<<'\n';
                for(auto& s:values) {
                    row("skill")<<label<<'\t'<<s.SetIndex<<'\t'<<s.StatId<<'\t'<<s.Value<<'\n';
                    skillRows.push_back(label+"   "+std::to_string(s.SetIndex)+" / "+
                                        std::to_string(s.StatId)+"   "+std::to_string(s.Value));
                }
            }
        }
        row("matches")<<clean(filter)<<"\t\t\t"<<matched<<'\n';
        auto chunk=stream.str();
        if(data.size()+chunk.size()>32*1024*1024) return stop("32 MiB limit reached");
        data+=chunk; ++count;
        if(id && hp<=0) stop("Target died");
    }
    void save() {
        try {
            auto dir=DirectoryPath();
            if(dir.empty()) { saved="No plugin directory supplied"; return; }
            dir/="captures";
            std::filesystem::create_directories(dir);
            auto file=(bossRun?"Boss-":groupRun?"Group-":"Decay-")+std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count())+".tsv";
            std::ofstream out(dir/file,std::ios::binary);
            out<<data; out.close();
            if(bossRun && out) {
                auto uiFile="BossUI-"+file.substr(5);
                std::ofstream uiOut(dir/uiFile,std::ios::binary);
                uiOut<<uiData;uiOut.close();
                saved=uiOut?"Saved captures/"+file+" and "+uiFile:"Entity file saved. UI file write failed.";
                return;
            }
            saved=out ? "Saved to captures/"+file : "Write failed. Check folder permissions.";
        } catch(...) { saved="Cannot create capture. Check folder permissions."; }
    }
    void DrawUI() override {
        tick(Clock::now());
        if(!HostCompatible() || !ctx()->ImGuiContext) return;
        ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx()->ImGuiContext));
        if(overlay.opt.enabled)overlay.draw(ctx(),DirectoryPath(),running?(groupRun?candidate:id):0);
        else overlay.clear();
        if(!running || !hud) return;
        ImGui::SetNextWindowPos({18,170},ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.82f);
        if(ImGui::Begin("##poe_advancedHealthBarsLive",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoInputs|
                       ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoSavedSettings)) {
            if(bossRun) {
                ImGui::Text("BOSS   %.1fs / 90s    %zu IDs    %d UI nodes",elapsed/1000.,roster.size(),uiCount);
            } else if(groupRun) {
                ImGui::TextColored({0.77f,0.64f,1,1},"GROUP    %.1fs / 45s    * preferred",elapsed/1000.);
                ImGui::TextUnformatted(groupSummary.c_str());
            } else {
            ImGui::TextColored({0.77f,0.64f,1,1},"DECAY PROBE    %.1fs / 45s",elapsed/1000.);
            if(id) ImGui::Text("#%u   HP %d   ES %d   Stats %d",id,hp,es,stats);
            ImGui::Text("Skill matches %d   Rows %zu",matched,skillRows.size());
            for(auto& b:effects) if(normalized(b.Name).find("decay")!=std::string::npos)
                ImGui::Text("%s   Chg %d   Eff %d",b.Name.c_str(),b.Charges,b.Effectiveness);
            }
        }
        ImGui::End();
    }
    bool WantsOverlay() const override {return true;}
    void DrawSettings() override {
        if(!ctx()->ImGuiContext) return;
        ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx()->ImGuiContext));
        if(!HostCompatible()) { ImGui::TextUnformatted("Incompatible host SDK"); return; }
        auto now=Clock::now();
        tick(now);
        ImGui::TextColored({0.77f,0.64f,1,1},"ADVANCED HEALTH BARS    /    0.7.1");
        overlay.menu(ctx(),DirectoryPath());
        ImGui::TextUnformatted("Diagnostic recorder");
        if(id && !data.empty() && !groupRun) {
            if(currentPool>=0) ImGui::Text("Decay %d    Estimated coverage %.2f s",currentPool,currentPool/overlay.opt.rate);
            if(meter.span>0) {
                ImGui::Text("Candidate %.1f Decay/s over %.3f s    Debuff %.3f s",meter.rate,meter.span,meter.duration);
                if(!running && meter.rate>=1 && meter.rate<=1e8f && meter.duration>=.01f &&
                   ImGui::Button("Use measured rate and duration")) {
                    overlay.opt.rate=meter.rate; overlay.opt.duration=meter.duration;
                    overlay.opt.calibrated=true; overlay.settings(DirectoryPath(),true);
                }
            } else ImGui::TextWrapped("Calibration needs at least 0.4 s of falling positive Decay during Soulrend with no active decay_gain.");
        }
        ImGui::Text("%s   %d samples   %.1f s",state.c_str(),count,elapsed/1000.);
        ImGui::Checkbox("Show recording status in game",&hud);
        if(data.empty()) {
            if(now>=refresh) { scan(); refresh=now+std::chrono::seconds(1); }
            ImGui::InputTextWithHint("##bossTitle","Optional exact boss name from top bar",bossName,sizeof(bossName));
            ImGui::SameLine();
            if(ImGui::Button("Record boss phases")){begin(0,true);return;}
            ImGui::TextDisabled("90 s / nearby uniques and top UI candidates. No target selection needed.");
            ImGui::Checkbox("Record overlapping group",&groupMode);
            if(groupMode) ImGui::TextWrapped("Click one matching row before attacking. Follow the initial IDs for 45 s. * marks a candidate only. Stop and save Group TSV.");
            else {
            ImGui::Text("Skill filter   %s",filter.c_str());
            if(ImGui::BeginCombo("Skill override","Auto or select from active skills")) {
                if(ImGui::Selectable("Auto - Soulrend")) filter="soulrend";
                int i=0;
                for(auto& n:names) {
                    ImGui::PushID(++i);
                    if(!n.empty() && ImGui::Selectable(n.c_str())) filter=normalized(n);
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            if(ImGui::Button("Record skill only")) begin(0);
            }
            ImGui::Separator();
            ImGui::TextWrapped("Select a monster to record for 45 seconds. Start before applying Decay.");
            if(targets.empty()) ImGui::TextDisabled("No live monsters in the current snapshot.");
            for(auto t:targets) {
                char buf[160];
                snprintf(buf,sizeof(buf),"#%u   %.0f units   HP %d / %d   rarity %d###target%u",
                         t.id,t.distance,t.hp,t.maxhp,t.rarity,t.id);
                if(ImGui::Selectable(buf)) begin(t.id);
                ImGui::TextDisabled("   %s   (%.2f, %.2f)   %s",t.name.c_str(),t.x,t.y,t.flags.c_str());
            }
            return;
        }
        if(running) {
            if(ImGui::Button("Stop recording")) stop("Stopped");
        } else {
            if(ImGui::Button(bossRun?"Save Boss TSVs":groupRun?"Save Group TSV":"Save TSV")) save();
            ImGui::SameLine();
            if(ImGui::Button("Discard and reset")) ImGui::OpenPopup("Clear recording?");
            if(ImGui::BeginPopup("Clear recording?")) {
                if(ImGui::Button("Clear in-memory recording")) {
                    data.clear(); uiData.clear(); saved.clear(); count=0; elapsed=0; refresh={};
                    state="Ready"; ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
            ImGui::TextUnformatted(saved.c_str());
        }
        if(groupRun) {
            if(bossRun)ImGui::Text("Boss phases   %zu IDs   %d UI candidates in last sample",roster.size(),uiCount);
            else ImGui::Text("Group anchored on #%u   %zu IDs   * preferred",id,roster.size());
            ImGui::TextUnformatted(groupSummary.c_str());
            return;
        }
        ImGui::Text("Target #%u   HP %d   ES %d   %d enemy stats",id,hp,es,stats);
        ImGui::Text("Skill matches %d   %zu raw rows",matched,skillRows.size());
        if(skillRows.empty()) ImGui::TextWrapped("No evaluated rows. Check the filter and open the skill details in game.");
        if(ImGui::CollapsingHeader("Raw effects",ImGuiTreeNodeFlags_DefaultOpen))
            for(auto& b:effects) ImGui::Text("%s   Chg %d   Eff %d   %.2f / %.2fs   source %u",
                b.Name.c_str(),b.Charges,b.Effectiveness,b.TimeLeft,b.TotalTime,b.SourceEntityId);
        if(ImGui::CollapsingHeader("Enemy stats with changing values"))
            for(auto& [key,v]:ranges) if(v.changes)
                ImGui::Text("%d / %d   %d -> %d   range %d .. %d   changes %d",
                            key.first,key.second,v.first,v.last,v.low,v.high,v.changes);
        if(ImGui::CollapsingHeader("Skill rows    /    set, stat ID, raw value"))
            for(auto& line:skillRows) ImGui::TextUnformatted(line.c_str());
    }
};
extern "C" PLUGIN_API Plugin* CreatePlugin() { return new Probe; }
extern "C" PLUGIN_API void DestroyPlugin(Plugin* p) { delete p; }
POEFIXER_PLUGIN_INFO("poe_advancedHealthBars","Advanced Health Bars","0.7.1","Local",
    "Enemy health bars, debuffs, estimated Decay coverage and the Soulrend recorder.")

