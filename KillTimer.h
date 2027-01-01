#pragma once
#include <future>

namespace bars {
// Time to kill: from the first life or shield an enemy loses to its death, on a
// clock that stops while the game is paused. One timer per entity.
struct KillTimer {
    // Recordings show that a dying enemy usually leaves the snapshot with some life
    // left instead of reaching 0. Gone for this long while near the player is a kill.
    static constexpr double goneAfter=.3;
    static constexpr float nearby=90;
    // Life over the fight, for unique enemies only.
    struct Point { double time;int hp,es;bool locked; };
    static constexpr double pointEvery=.095; // About 0.1 s, just under it so that no frame is missed.
    static constexpr size_t maxPoints=9000;  // 15 minutes.
    // Buffs, debuffs and stats of a unique enemy: everything at the first hit, then only changes.
    struct Value {
        int value=0,effect=0;
        float left=0;
    };
    struct Change {
        double time;
        char kind,action; // kind: b buff, s stat, t stat from buffs. action: + new, = changed, - gone.
        std::string name;
        Value value;
    };
    static constexpr size_t maxChanges=20000;
    using State=std::map<std::pair<char,std::string>,Value>;
    struct History {
        State now;
        std::vector<Change> changes;
        int reads=0;
        double spent=0,slowest=0; // Milliseconds.
        void update(double time,State&& next) {
            for(auto& [key,v]:next) {
                auto old=now.find(key);
                if(old==now.end())add(time,key,'+',v);
                // The remaining time always runs down, so it is no change.
                else if(old->second.value!=v.value || old->second.effect!=v.effect)add(time,key,'=',v);
            }
            for(auto& [key,v]:now)if(!next.contains(key))add(time,key,'-',{});
            now=std::move(next);
        }
    private:
        void add(double time,const std::pair<char,std::string>& key,char action,const Value& v) {
            if(changes.size()<maxChanges)changes.push_back({time,key.first,action,key.second,v});
        }
    };
    struct NoState { bool operator()(const Entity&,State&) const {return false;} };
    struct Kill {
        uint32_t id=0;
        uint64_t order=0; // 0: no kill yet
        double seconds=0,untargetable=0;
        int rarity=0,level=0,maxHp=0,maxEs=0,firstHp=0,lastHp=0;
        float distance=0;
        bool gone=false;
        uintptr_t life=0;
        std::wstring path;
        std::string area;
        std::vector<Point> curve;
        History history;
    };
    struct Track {
        int hp=0,es=0,maxHp=0,maxEs=0,firstHp=0,rarity=0;
        float x=0,y=0;
        uintptr_t life=0;
        double start=-1,missing=-1,untargetable=0;
        bool done=false,away=false;
        uint64_t seen=0;
        std::wstring path;
        std::vector<Point> curve;
        History history;
    };
    std::unordered_map<uint32_t,Track> tracks;
    Kill last[4];           // Latest kill of each rarity. Survives area changes.
    std::vector<Kill> fresh; // Kills found by the latest sample.
    double clock=0;
    Clock::time_point wall{};
    uint64_t frame=0,kills=0;
    void clear() {
        if(!tracks.empty())tracks.clear();
        fresh.clear();wall={};
    }
    const Kill* latest(int rarities) const {
        const Kill* best=nullptr;
        for(int i=0;i<4;++i)
            if((rarities>>i&1) && last[i].order && (!best || last[i].order>best->order))best=&last[i];
        return best;
    }
    // locked(entity) tells whether a unique enemy cannot be targeted right now.
    // read(entity,state) fills in its buffs and stats, or returns false when it cannot.
    template<class Locked,class Read=NoState>
    void sample(const std::vector<Entity>& entities,const Entity& player,const std::string& area,int level,
                Clock::time_point now,bool paused,Locked&& locked,Read&& read={}) {
        fresh.clear();
        double step=wall==Clock::time_point{}?0:std::chrono::duration<double>(now-wall).count();
        wall=now;
        if(paused)return;
        clock+=step;
        // Bosses reset when the player dies, so the next attempt starts from zero.
        if(player.MaxHP>0 && player.CurrentHP<=0){tracks.clear();return;}
        ++frame;
        for(const auto& e:entities) {
            if(!e.IsValid || !e.Id || e.EntityType!=EntityType::Monster || e.MaxHP<=0 ||
               e.EntityState==EntityState::MonsterFriendly || !positioned(e))continue;
            auto [it,first]=tracks.try_emplace(e.Id);
            auto& t=it->second;
            if(t.seen==frame)continue;
            if(first){t.firstHp=e.CurrentHP;t.rarity=std::clamp(e.Rarity,0,3);}
            else if(t.start<0 && damageTarget(e) && t.maxHp==e.MaxHP && t.maxEs==e.MaxES &&
                    (e.CurrentHP<t.hp || e.CurrentES<t.es)) {
                t.start=clock;
                t.path=e.Path;
            }
            t.seen=frame;t.missing=-1;t.away=false;
            t.hp=e.CurrentHP;t.es=e.CurrentES;t.maxHp=e.MaxHP;t.maxEs=e.MaxES;
            t.rarity=std::clamp(e.Rarity,0,3);
            t.x=e.GridPositionX;t.y=e.GridPositionY;t.life=e.Components.Life;
            if(t.start<0)continue;
            if(t.hp<=0) {
                if(!t.done)finish(e.Id,t,clock,false,player,area,level);
                continue;
            }
            if(t.done) {
                // It was only away for a phase. Take the kill back and keep the first start.
                t.done=false;
                if(last[t.rarity].id==e.Id)last[t.rarity]={};
            }
            if(t.rarity==3) {
                const bool untargetable=locked(e);
                if(untargetable)t.untargetable+=step;
                const double time=clock-t.start;
                if(t.curve.size()<maxPoints && (t.curve.empty() || time-t.curve.back().time>=pointEvery)) {
                    t.curve.push_back({time,t.hp,t.es,untargetable});
                    State state;
                    auto began=Clock::now();
                    if(read(e,state)) {
                        t.history.update(time,std::move(state));
                        double ms=std::chrono::duration<double,std::milli>(Clock::now()-began).count();
                        ++t.history.reads;t.history.spent+=ms;
                        t.history.slowest=std::max(t.history.slowest,ms);
                    }
                }
            }
        }
        for(auto it=tracks.begin();it!=tracks.end();) {
            auto& t=it->second;
            if(t.seen!=frame) {
                if(t.start<0){it=tracks.erase(it);continue;}
                if(t.missing<0)t.missing=clock;
                if(!t.done && !t.away && clock-t.missing>=goneAfter) {
                    // Far away means out of range, not dead.
                    if(!(distance(t,player)<=nearby))t.away=true;
                    else if(shared(t))it->second.done=true;
                    else finish(it->first,t,t.missing,true,player,area,level);
                }
            }
            ++it;
        }
    }
    static std::string text(double seconds) {
        char buf[40];
        auto tenths=int64_t(std::llround(std::max(0.,seconds)*10));
        if(tenths<600)snprintf(buf,sizeof(buf),"%lld.%lld s",(long long)tenths/10,(long long)tenths%10);
        else snprintf(buf,sizeof(buf),"%lld m %02lld.%lld s",(long long)tenths/600,(long long)tenths%600/10,(long long)tenths%10);
        return buf;
    }
private:
    static float distance(const Track& t,const Entity& player) {
        return std::hypot(t.x-player.GridPositionX,t.y-player.GridPositionY);
    }
    // One monster can have several IDs with the same life. It lives while any of them does.
    bool shared(const Track& t) const {
        return t.life && std::any_of(tracks.begin(),tracks.end(),[&](auto& pair){
            auto& o=pair.second;
            return o.seen==frame && o.hp>0 && o.life==t.life && o.path==t.path;
        });
    }
    void finish(uint32_t id,Track& t,double end,bool gone,const Entity& player,const std::string& area,int level) {
        t.done=true;
        for(auto& k:fresh)if(t.life && k.life==t.life && k.path==t.path)return;
        Kill k;
        k.id=id;k.order=++kills;k.seconds=end-t.start;k.untargetable=t.untargetable;
        k.rarity=t.rarity;k.level=level;k.maxHp=t.maxHp;k.maxEs=t.maxEs;k.firstHp=t.firstHp;k.lastHp=t.hp;
        k.distance=distance(t,player);k.gone=gone;k.life=t.life;k.path=t.path;k.area=area;
        last[t.rarity]=k;
        if(t.rarity==3) {
            k.curve=t.curve; // Copied, as the enemy may return and go on.
            k.curve.push_back({k.seconds,t.hp,t.es,false});
            k.history=t.history;
        }
        fresh.push_back(std::move(k));
    }
};

// Entities and areas carry no display name. POEFixer's local text catalog has it by ID.
struct MonsterNames {
    std::map<std::string,std::string> known;
    std::future<std::string> job;
    std::string asked;
    static std::string key(std::wstring_view path) {
        std::string s;
        for(wchar_t c:path.substr(0,path.find(L'@')))s+=c<128?char(c):'?';
        return s;
    }
    // "DoryaniPastMap" becomes "Doryani Past Map".
    static std::string fromPath(const std::string& key) {
        std::string s;
        for(char c:key.substr(key.rfind('/')+1)) {
            if(c=='_'){if(!s.empty() && s.back()!=' ')s+=' ';continue;}
            if(!s.empty() && c>='A' && c<='Z' && s.back()>='a' && s.back()<='z')s+=' ';
            s+=c;
        }
        while(!s.empty() && s.back()==' ')s.pop_back();
        return s.empty()?"Unknown":s;
    }
    static std::string unescape(const std::string& in,size_t at) {
        std::string s;
        for(size_t i=at;i<in.size() && in[i]!='"' && s.size()<200;++i) {
            if(in[i]!='\\'){s+=in[i];continue;}
            if(++i>=in.size())break;
            if(in[i]=='u' && i+4<in.size()) {
                unsigned c=unsigned(strtoul(in.substr(i+1,4).c_str(),nullptr,16));
                i+=4;
                if(c<0x80)s+=char(c);
                else if(c<0x800){s+=char(0xC0|c>>6);s+=char(0x80|(c&63));}
                else {s+=char(0xE0|c>>12);s+=char(0x80|(c>>6&63));s+=char(0x80|(c&63));}
            } else s+=in[i]=='n' || in[i]=='t' || in[i]=='r'?' ':in[i];
        }
        return s;
    }
    // Entries read ["<64 hex digits>","<text>",...,["balance/monstervarieties/<path>/Name",...]].
    static std::string find(const std::string& json,const std::string& key) {
        size_t at=json.find("\"balance/"+key+"/Name\"");
        while(at!=std::string::npos && at>0) {
            at=json.rfind("[\"",at-1);
            if(at==std::string::npos)break;
            if(json.compare(at+66,3,"\",\"")==0 &&
               std::all_of(json.begin()+at+2,json.begin()+at+66,[](unsigned char c){return std::isxdigit(c)!=0;}))
                return unescape(json,at+69);
        }
        return {};
    }
    static std::string read(fs::path file,std::string key) {
        try {
            std::ifstream in(file,std::ios::binary);
            auto size=fs::file_size(file);
            if(!in || size>200000000)return {};
            std::string json(size_t(size),'\0');
            in.read(json.data(),std::streamsize(size));
            return find(json,key);
        } catch(...) {return {};}
    }
    // The catalog has 40 MB, so read it in the background and only when a name is wanted.
    std::string monster(const fs::path& dir,std::wstring_view path) {
        auto id=key(path);
        return get(dir,"monstervarieties/"+id,fromPath(id));
    }
    // The snapshot names areas by ID, such as "MapWillow".
    std::string area(const fs::path& dir,const std::string& id) {
        if(id.empty())return "Unknown map";
        return get(dir,"worldareas/"+id,fromPath(id.starts_with("Map") && id.size()>3?id.substr(3):id));
    }
    std::string get(fs::path dir,const std::string& id,const std::string& fallback) {
        if(job.valid() && job.wait_for(0s)==std::future_status::ready)known[asked]=job.get();
        auto it=known.find(id);
        if(it!=known.end())return it->second.empty()?fallback:it->second;
        if(!job.valid() && !dir.empty()) {
            if(!dir.has_filename())dir=dir.parent_path();
            asked=id;
            try {
                job=std::async(std::launch::async,read,dir.parent_path().parent_path()/"Resources"/"text"/"en"/"catalog.json",id);
            } catch(...) {known[id]={};}
        }
        return fallback;
    }
};
} // namespace bars
