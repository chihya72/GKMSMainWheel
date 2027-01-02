// Include in one C++20 translation unit. Operates on detached snapshots. No game or UI dependencies.
// Uses the GKMSMainWheel native headers in MainWheel (AGPL-3.0-or-later).
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#if defined(_WIN32)
#include <future>
#include <thread>
#endif
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include "ExamSnapshot.hpp"
#include "SolverRuntime.hpp"
#include "SolveConditions.hpp"
#include "SelectionMatch.hpp"
#include "Tops.hpp"
#include <mutex>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <stdexcept>
#include <nlohmann/json.hpp>
#include <zlib.h>
#define GKMS_LOCALIFY_PLUGIN 1
#if __has_include("MainWheel/core_search.h")
#include "MainWheel/core_search.h"
#else
#include "../../GakumasCLI/native/core_search.h"
#endif
#undef GKMS_LOCALIFY_PLUGIN
#ifndef SOLVER_STAGE
#define SOLVER_STAGE(...) ((void)0)
#define SOLVER_TRACE(...) ((void)0)
#define SOLVER_GROUP(name) ((void)0)
#endif

namespace ExamMobile {
using Json=nlohmann::json;
using std::string;
using std::to_string;
using Clock=std::chrono::steady_clock;
using Error=std::runtime_error;
#ifdef GKMS_EMBEDDED_TABLES
#include "Tables.inc"
#endif
static_assert(sizeof(MasterDesc)==1528 && sizeof(ExamStateP)==136176 && sizeof(Card)==1288);
const Json& field(const Json& obj,const char* key) {
    static const Json none;
    auto it=obj.find(key);
    return it==obj.end()?none:*it;
}
int64_t num(const Json& r,const char* key,int64_t def=0) {
    auto& v=field(r,key);
    return v.is_number_integer()?v.get<int64_t>():def;
}
bool flag(const Json& r,const char* k,bool def=false) {
    auto& v=field(r,k);
    return v.is_boolean()?v.get<bool>():def;
}
string str(const Json& r,const char* key) {
    auto& v=field(r,key);
    return v.is_string()?v.get<string>():string();
}
template<typename T,size_t N>
T& append(T (&a)[N],int32_t& count) {
    if (count<0 || size_t(count)>=N) throw Error("局面超出引擎容量");
    return a[count++];
}

#include "Policy.inl"
// Layout 27 neutral snapshot. An external table supplies rules, never live state.
// Keep in sync with the one-card initialization in compile_tables.py.
static void defaultExam(ExamStateP& s) {
    std::memset(&s,0,sizeof s);
    s._exam_start_dispatched=s.client_turn_end_order=1;
    s.current_parameter_type=s.plan_type=s.limit_turn=s.turn=1;
    s.max_stamina=s.stamina=s.playable=s.turn_playable_base=s.turn_playable_start=1;
    s.aggressive_additive_multiple=s.lesson_buff_additive_multiple=s.lesson_buff_multiple=1.;
    s.lesson_parameter_multiple=s.parameter_buff_additive_multiple=1.;
    s.review_additive_multiple=s.review_multiple=1.;
    s.over_preservation_lesson_multiplier=s.over_preservation_stamina_multiplier=
        std::numeric_limits<double>::quiet_NaN();
    s.block_add_down_until_turn=s.block_restriction_until_turn=GKMS_NONE_I64;
    s.buff_consumption_add_active_from_turn=s.buff_consumption_add_until_turn=GKMS_NONE_I64;
    s.gimmick_parameter_debuff_until_turn=s.last_played_card_category=GKMS_NONE_I64;
    s.lesson_change_specify=s.lesson_parameter_multiple_depend_until_turn=GKMS_NONE_I64;
    s.lesson_parameter_multiple_until_turn=s.oikomi_threshold=GKMS_NONE_I64;
    s.parameter_buff_multiple_until_turn=s.parameter_buff_until_turn=GKMS_NONE_I64;
    s.review_count_add_until_turn=s.score_limit=s.slump_until_turn=GKMS_NONE_I64;
    s.stamina_consumption_add_active_from_turn=s.stamina_consumption_add_until_turn=GKMS_NONE_I64;
    s.stamina_consumption_down_until_turn=s.stamina_recover_add_until_turn=GKMS_NONE_I64;
    s.stamina_recover_restriction_until_turn=s.panic_until_turn=GKMS_NONE_I64;
    s.parameter_buff_multiple_fresh_turn=GKMS_NONE_I64;
    s.playing_card=-1;
    s.n_turn_start_hand_numbers=1;
    s.turn_start_hand_numbers[0].n=1;
}

struct Data {
    int revision=0;
    string master;
    std::vector<Strategy> profiles;
    const Strategy& profile(const Json& row) const {
        for(const auto& s:profiles)if(s.fits(row))return s;
        static const Strategy defaults;
        return defaults;
    }
    std::vector<uint64_t> raw;
    MasterDesc normal{},refine{};
    std::vector<CardRow> modeCards;
    const uint8_t* tiers{};
    const int32_t* unique{};
    int uniqueCount=0;
    const ExamStateP* initial{};
    // The strings are finalized before indexing and outlive their views.
    std::vector<string> strings;
    std::unordered_map<std::string_view,int> index;
    Data(const Data&) = delete;
    Data& operator=(const Data&) = delete;
    Json stages,names;
    int id(const string& key) const {
        auto p=index.find(key);
        return key.empty()||p==index.end() ? -1:p->second;
    }
    const string& label(int n) const {
        static const string none;
        return n>=0&&size_t(n)<strings.size()?strings[n]:none;
    }
    explicit Data(const Json* pack=nullptr) {
        unsigned long size=0;
        if(pack){
            keys(*pack,{"format","rules","layout","revision","master","rawSize","tables","strategies","aliases"});
            bounded(*pack,"format",1,1);bounded(*pack,"layout",27,27);bounded(*pack,"rules",91,91);
            revision=bounded(*pack,"revision",1,INT32_MAX);
            size=bounded(*pack,"rawSize",sizeof(ExamStateP)+sizeof(MasterDesc),6*1024*1024);
            master=str(*pack,"master");
            requirePack(!master.empty()&&master.size()<=128);
            const auto& list=pack->at("strategies");
            requirePack(list.is_array()&&list.size()<=128);
            for(const auto& strategy:list)profiles.push_back(Strategy::read(strategy));
        }
        SOLVER_STAGE("tables","decode");
        std::vector<unsigned char> zipped;
        unsigned bits=0, nbits=0;
        auto decode=[&](std::string_view chars){for(unsigned char c:chars) {
            if(c=='=')break;
            requirePack((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='+'||c=='/');
            unsigned v=c>='a'?c-'a'+26:c>='A'?c-'A':c>='0'?c-'0'+52:c=='+'?62:63;
            bits=(bits<<6)|v;
            nbits+=6;
            if(nbits>=8){ nbits-=8; zipped.push_back(uint8_t(bits>>nbits)); }
        }};
        if(pack)decode(pack->at("tables").get_ref<const string&>());
#ifdef GKMS_EMBEDDED_TABLES
        else {size=rawSize;for(auto part:encoded)decode(part);}
#else
        else throw Error("请先加载求解器数据");
#endif
        SOLVER_STAGE("tables","uncompress");
        requirePack(size%8==0);
        raw.resize(size/8);
        uLongf length=size;
        if(uncompress(reinterpret_cast<Bytef*>(raw.data()),&length,zipped.data(),zipped.size())!=Z_OK ||
              length!=size) throw Error("求解数据解压失败");
        std::vector<unsigned char>().swap(zipped);
        SOLVER_STAGE("tables","restore");
        size_t off=0, last=0;
        auto block=[&](size_t expected)->const void*{
            if(off>=raw.size()) throw Error("求解数据缺失");
            last=raw[off++];
            if((expected&&expected!=last)||last>(raw.size()-off)*8) throw Error("求解数据布局不兼容");
            const void* out=raw.data()+off;
            off+=(last+7)/8;
            return out;
        };
        std::memcpy(&normal,block(sizeof(normal)),sizeof(normal));
        requirePack(normal.n_strings>0&&normal.n_strings<=int(size/32));
#define RESTORE_PTR(x) do { requirePack(!normal.x&&normal.n_##x>=0&&size_t(normal.n_##x)<=size/sizeof(*normal.x)); \
        normal.x=static_cast<decltype(normal.x)>(block(sizeof(*normal.x)*normal.n_##x)); \
        requirePack(last==sizeof(*normal.x)*size_t(normal.n_##x)); } while(false)
        RESTORE_PTR(card_enchants); RESTORE_PTR(effects); RESTORE_PTR(triggers);
        RESTORE_PTR(enchants); RESTORE_PTR(searches); RESTORE_PTR(cards);
        RESTORE_PTR(links); RESTORE_PTR(custs); RESTORE_PTR(grows); RESTORE_PTR(pools);
        RESTORE_PTR(drinks); RESTORE_PTR(pool32); RESTORE_PTR(pool64);
#undef RESTORE_PTR
        requirePack(!normal.by_sid);
        normal.by_sid=static_cast<const int32_t*>(block(8*normal.n_strings*sizeof(int32_t)));
        if(pack)validateMaster(normal);
        refine=normal;
        refine.es_turn_end_recovery=0;
        tiers=static_cast<const uint8_t*>(block(normal.n_strings));
        unique=static_cast<const int32_t*>(block(0));
        requirePack(last%4==0);
        uniqueCount=int(last/4);
        for(int i=0;i<uniqueCount;++i)requirePack(unique[i]>=-1&&unique[i]<normal.n_strings);
        initial=static_cast<const ExamStateP*>(block(sizeof(ExamStateP)));
        if(pack) defaultExam(*const_cast<ExamStateP*>(initial));
        auto bytes=static_cast<const char*>(block(0));
        requirePack(off==raw.size()&&last>0);
        auto aux=Json::parse(bytes,bytes+last,packDepth);
        requirePack(aux.is_array()&&aux.size()==3&&aux.at(0).is_array()&&aux.at(1).is_object()&&aux.at(2).is_object());
        auto& labels=aux.at(0);
        strings.reserve(labels.size());
        for(auto& label:labels) strings.push_back(std::move(label.get_ref<string&>()));
        if(strings.size()!=size_t(normal.n_strings)) throw Error("主数据不完整");
        index.reserve(strings.size());
        for(size_t i=0;i<strings.size();++i) index.emplace(strings[i],int(i));
        // The wire table retains ProduceCard.isEndTurnLost. Only the refine
        // setting uses it. Older v1/v2 packs compiled the Tower view instead.
        const bool hasLostRows=std::any_of(normal.cards,normal.cards+normal.n_cards,
            [](const CardRow& c){return c.end_turn_lost!=0;});
        if(hasLostRows){
            modeCards.assign(normal.cards,normal.cards+normal.n_cards);
            for(auto& c:modeCards)c.end_turn_lost=0;
            normal.cards=modeCards.data();
        }else if(!pack||revision<=2){
            const int alpha=id("p_card-01-ref-1_099");
            if(alpha>=0){
                modeCards.assign(normal.cards,normal.cards+normal.n_cards);
                for(auto& c:modeCards)if(c.id==alpha&&(c.upg==0||c.upg==1))c.end_turn_lost=1;
                refine.cards=modeCards.data();
            }
        }
        stages=std::move(aux.at(1));
        names=std::move(aux.at(2));
        if(pack){
            for(const auto& stage:stages){
                requirePack(stage.is_array()&&stage.size()<4096);
                for(const auto& item:stage){
                    requirePack(item.is_array()&&item.size()==9);
                    for(const auto& n:item)requirePack(n.is_number_integer());
                    for(int k:{3,7})requirePack(item.at(k)>=-1&&item.at(k)<normal.n_strings);
                }
            }
            if(pack->contains("aliases")){
                const auto& aliases=pack->at("aliases");
                requirePack(aliases.is_object()&&aliases.size()<=256);
                strings.reserve(strings.size()+aliases.size());
                index.clear();
                for(size_t i=0;i<size_t(normal.n_strings);++i)index.emplace(strings[i],int(i));
                for(auto it=aliases.begin();it!=aliases.end();++it){
                    int dest=id(it.value().get<string>());
                    requirePack(dest>=0&&id(it.key())<0&&!it.key().empty()&&it.key().size()<256);
                    strings.push_back(it.key());index.emplace(strings.back(),dest);
                }
            }
        }
    }
};
// A position owns its tables for as long as Core can reference their storage.
static std::mutex packLock;
static std::shared_ptr<const Data> tables;
static std::shared_ptr<const Data> data(){
    std::lock_guard guard(packLock);
    if(!tables)tables=std::make_shared<Data>();
    return tables;
}
int ActivePack(){std::lock_guard guard(packLock);return tables?tables->revision:0;}
int InspectPack(const string& payload,bool activate,string& error,const std::function<void(int)>& persist){
    try{
        error.clear();
        requirePack(payload.size()<=PackLimit);
        auto pack=Json::parse(payload,packDepth);
        auto d=std::make_shared<Data>(&pack);
        auto rev=d->revision;
        if(activate){
            std::lock_guard guard(packLock);
            requirePack(!solving.load(),BusyMessage);
            if(persist)persist(rev);
            tables=std::move(d);
        }
        return rev;
    }catch(const std::exception& e){error=e.what();return 0;}
}
Num integer(int64_t n) {return Num{n,0,0};}
Num real(double d) {return Num{0,d,1};}
Num optional(int64_t n) {return n?integer(n):Num{0,0,2};}
void layer(TupleList& list,std::initializer_list<Num> vals) {
    if(list.n>=GKMS_MAX_LAYERS||vals.size()>GKMS_MAX_TUPLE)throw Error("效果层数过多");
    list.len[list.n]=int(vals.size());
    std::copy(vals.begin(),vals.end(),list.v[list.n++]);
}
// Same ordering in the native policy, retained openings and verified continuations.
// Keep the displayed score in game units, separate from resource priorities.
struct RouteValue {
    int64_t major=0,score=-1,minor=0;
    bool beats(const RouteValue& other) const {
        if(score<0||other.score<0)return score>=0&&other.score<0;
        if(major!=other.major)return major<other.major;
        if(score!=other.score)return score>other.score;
        return minor>other.minor;
    }
};
#include "MissionRules.inl"
struct TopsObjective {
    struct Mission {
        int number=0,threshold=0,reward=0;
        int64_t resourceType=-1;
        string resourceId;
    };
    std::array<Mission,3> missions{};
    Tops mode;
    TowerGoals tower;
    bool priority=prioritizeMissions.load(), manualGoal=false;
    int expectedTasks=0;
    int64_t target=0;
    bool carry=false,partial=false,mixedRewards=false;
    explicit TopsObjective(const Json& row):mode(row),expectedTasks(int(field(row,"refineMissions").size())){}
    void configure(int goal,int64_t line,bool manual){
        target=line;
        manualGoal=manual;
        carry=mode.canCarry()&&goal==1&&line>0;
        if(manual&&mode.rival>=line)carry=false;
    }
    int64_t reward(const ExamStateP& st)const{
        if(!mode.active())return 0;
        int64_t sum=0;
        for(int i=0;i<st.n_missions;++i){
            auto& m=missions[i];
            if(m.threshold>0&&st.mission_hits[i]>=m.threshold)
                sum+=mixedRewards?1:m.reward;
        }
        return sum;
    }
    // Unknown progress prevents a full-goal stop. The score remains usable
    // and the objective below still ranks only the conditions we can verify.
    bool prioritize()const{return priority&&(tower.requested||(mode.active()&&(expectedTasks>0||partial)));}
    bool needsFullResult(const Json& result)const{
        if(!prioritize())return false;
        const auto& progress=field(result,"mission");
        return !flag(progress,"known")||!flag(progress,"complete")||
               !result.value("missionVerified",true);
    }
    static string taskCondition(const Data& db,const Core& c,const TriggerRow& tr){
        if(tr.n_fst==1&&tr.n_fsv==1){
            const auto type=P64(&c,tr.fst_off)[0], n=P64(&c,tr.fsv_off)[0];
            const bool neg=tr.n_fsc&&P64(&c,tr.fsc_off)[0]==1;
            if(type==60&&neg&&n==1)return "有一回合体力消耗为 0";
            if(type==56&&!neg)return "单回合至少使用 "+to_string(n)+" 张技能卡";
            if(type==51&&!neg&&db.label(predicate_search_id(&c,&tr,0,0))=="p_card_search-lost-p_card-01-ref-1_099")
                return "除外区内至少 "+to_string(n)+" 张适应力α";
            if(type>=61&&type<=63&&!neg){
                string points=to_string(n);
                for(int j=int(points.size())-3;j>0;j-=3)points.insert(size_t(j),1,',');
                return (type==61?"歌唱得分至少 ":type==62?"舞蹈得分至少 ":"视觉得分至少 ")+points;
            }
        }
        return requirement(db,c,tr);
    }
    Json preview(const Data& db,const Core& start,const Core& end)const{
        auto& st=end.g.st;
        if(tower.requested)return tower.preview(st,mode,priority);
        if(!mode.active()||(!expectedTasks&&!st.n_missions&&!partial))return nullptr;
        const bool known=!partial&&st.n_missions==expectedTasks&&expectedTasks>0;
        int completed=0;
        string reason;
        auto lines=Json::array();
        for(int i=0;i<st.n_missions;++i){
            auto& m=missions[i];
            auto* tr=trig_row(&end,st.mission_trigger[i]);
            auto text=tr?taskCondition(db,end,*tr):"条件待核验";
            const bool met=m.threshold>0&&st.mission_hits[i]>=m.threshold;
            completed+=met;
            if(!met&&reason.empty())reason=text+" 未达成";
            // Keep the text fallback meaningful even when a trigger fires more
            // than once. Raw hit counts and reward identity stay in tops.tasks.
            const auto status=!known||!tr||m.threshold<=0?"待核验":
                start.g.st.mission_hits[i]>=m.threshold?"已达成":met?"预计达成":"未达成";
            lines.push_back("任务 "+to_string(m.number)+" · "+status+" · "+text+
                (m.threshold>1?" · 需 "+to_string(m.threshold)+" 次":""));
        }
        if(!known)reason="部分任务条件或进度未读全";
        return {{"enabled",priority},{"known",known},{"completed",completed},{"total",expectedTasks},
                {"complete",known&&completed==expectedTasks},{"label",known?
                    "预计任务 "+to_string(completed)+"/"+to_string(expectedTasks):"任务待核验"},
                {"reason",reason},{"details",std::move(lines)}};
    }
    SolveConditions limits;
    RouteValue value(const Core& c)const{
        // Negative priorities are reserved for the user's mission preference.
        // Positive priorities steer the native policy towards feasibility,
        // even before the first qualifying route has been discovered.
        if(limits.constrained()){
            auto gap=limits.gap(c.g.st);
            if(gap)return {gap,c.g.st.score,0};
        }
        auto& st=c.g.st;
        RouteValue v{0,st.score,0};
        if(priority&&tower.active()){
            const int place=mode.placement(st.score);
            const int stars=tower.stars(st,place);
            const bool pass=place>0&&(mode.clearRank?place<=mode.clearRank:stars>0);
            if(pass)v.major=-1-stars;
            return v;
        }
        if(!mode.active()&&!mode.ordinaryLesson)return v;
        const int64_t hp=std::clamp<int64_t>(st.stamina,0,100000);
        const int64_t drinks=std::clamp<int64_t>(c.g.n_drinks,0,15);
        // Negative major keys rank before the raw score. An unqualified
        // route can never win on task progress alone. Each distinct mission
        // contributes its reward only once; use count for unlike resources.
        int achieved=0;
        int64_t objectives=0;
        if(priority&&mode.active()&&st.n_missions){
            for(int i=0;i<st.n_missions;++i)
                achieved+=missions[i].threshold>0&&st.mission_hits[i]>=missions[i].threshold;
            const int64_t all=(!partial&&achieved==expectedTasks&&achieved>0)?1:0;
            objectives=(all*3000001+reward(st))*4+achieved;
            int tier=0;
            if(mode.lesson){
                if(mode.perfect&&v.score>=mode.perfect)tier=2;
                else if(mode.success&&v.score>=mode.success)tier=1;
            }else if(mode.scoresKnown&&mode.target()&&v.score>=mode.target())tier=1;
            if(tier){
                const int64_t qualified=tier*2+(manualGoal&&v.score>=target);
                v.major=-(qualified*24000008+objectives);
            }
        }
        if(mode.course())
            v.minor=(hp*16+drinks)*64+std::clamp<int64_t>(63-st.turn,0,63);
        else if(mode.canCarry()){
            v.minor=drinks*100001+hp;
            if(carry&&v.score>=target)v.major=(v.major-1)*1600016-v.minor;
        }else v.minor=hp;
        return v;
    }
    Json describe(const Data& db,const Core& start,const Core& end)const{
        auto& st=end.g.st;
        Json tasks=Json::array();
        int completed=0,known=0;
        for(int i=0;i<st.n_missions;++i){
            auto& m=missions[i];
            if(m.threshold>0){++known;completed+=st.mission_hits[i]>=m.threshold;}
            const auto* trigger=trig_row(&end,st.mission_trigger[i]);
            tasks.push_back({{"number",m.number},{"id",db.label(st.mission_trigger[i])},
                {"condition",trigger?taskCondition(db,end,*trigger):""},
                {"current",start.g.st.mission_hits[i]},{"predicted",st.mission_hits[i]},
                {"threshold",m.threshold},{"reward",m.reward},{"resourceType",m.resourceType},{"resourceId",m.resourceId}});
        }
        return {{"section",mode.section},{"last",mode.finalExam()},{"success",mode.success},
            {"perfect",mode.perfect},{"opponent",mode.rival},{"line",mode.target()},
            {"estimated",mode.estimated},{"carry",carry},{"reward",reward(st)},
            {"completed",completed},{"known",known},{"mixedRewards",mixedRewards},{"partial",partial},{"tasks",std::move(tasks)}};
    }
};
struct Position {
    static const Json& checked(const Json& row) {
        if(row.contains("captureError"))throw Error(row.at("captureError").is_string() ?
            row.at("captureError").get<string>() : "局面采集失败");
        if(auto issue=SnapshotError(row))throw Error(issue);
        return row;
    }
    const Json& row;
    ConditionView conditions;
    TopsObjective tops;
    const std::shared_ptr<const Data> release=data();
    const Data& db=*release;
    std::unique_ptr<Core> core=std::make_unique<Core>();
    RoundDesc rd{};
    std::vector<GimmickRow> effects;
    // Core copies share these immutable, request-local tables with the round.
    std::vector<int32_t> poolPlanExceptions;
    std::vector<uint8_t> poolBlocked;
    std::unordered_map<int,int> slots;
    std::vector<int> bottles;
    std::vector<string> warnings;
    int reviewPassing=-1; // Legacy snapshots may omit IsPassingTurnStart.
    bool missingConsumption=false;
    int sid(const Json& v,const char* k) const {return db.id(str(v,k));}
    int lookup(const Json& v) const {return v.is_string()?db.id(v.get_ref<const string&>()):-1;}
    string uncertainInput;
    void warn(const string& msg,bool affectsScore=true) {
        if(affectsScore&&uncertainInput.empty())uncertainInput=msg.substr(0,msg.find("，"));
        if(std::find(warnings.begin(),warnings.end(),msg)==warnings.end())warnings.push_back(msg);
    }
    #include "Competition.inl"
    #include "ExamEquipment.inl"
    void restorePoolFilters(){
        for(bool blocked:{false,true}){
            const char* key=blocked?"produceCardBlackList":"planIgnoreProduceCardWhiteList";
            const auto& ids=field(row,key);
            if(field(row,"solverErrors").contains(key)||(!ids.is_null()&&!ids.is_array()))
                warn("随机卡池名单未读全，生成牌和后续牌序可能偏离");
            if(!ids.is_array())continue; // null is a normal, unrestricted client list
            for(const auto& value:ids){
                if(!value.is_string()){warn("随机卡池名单未读全，生成牌和后续牌序可能偏离");continue;}
                const int id=lookup(value);
                if(id<0)continue; // IDs absent from this master cannot occur in its pools.
                if(blocked){
                    if(poolBlocked.empty())poolBlocked.resize(db.normal.n_strings);
                    poolBlocked[id]=1;
                }else poolPlanExceptions.push_back(id);
            }
        }
        rd.n_research_cards=int(poolPlanExceptions.size());
        rd.research_cards=poolPlanExceptions.data();
        core->pool_blocked=poolBlocked.empty()?nullptr:poolBlocked.data();
    }
    void trigger(ExamStateP& st,const Json& x,int turns,bool passing,bool limited) {
        const auto& ids=field(x,"effectIdList");
        const auto& phases=field(x,"triggerPhaseTypes");
        const auto& values=field(x,"triggerPhaseValues");
        auto phase=phases.size()==1&&phases[0].is_number_integer()?phases[0].get<int>():0;
        int eid=sid(x,"statusEnchantId");
        auto en=ench_row(core.get(),eid);
        int tid=sid(x,"triggerId");
        if(tid<0&&en)tid=en->trigger;
        const auto* tr=trig_row(core.get(),tid);
        if(tr&&tr->n_phase==1)phase=int(P64(core.get(),tr->phase_off)[0]);
        const auto elapsed=num(x,"turnCount",-1);
        if((phase==21||phase==22||phase==42||phase==43)&&(elapsed<0||elapsed>st.turn)){
            warn("触发回合计数缺失，触发时机待确认");
        }
        // A timed status with its own master predicate is evaluated as a TES.
        // Inline timers instead hold an ordered queue of effects to run once.
        if((phase==21&&(!en||!tr))||phase==42) {
            if(flag(x,"isCountLimited") && !num(x,"count"))return;
            const auto span=tr&&tr->n_pval?P64(core.get(),tr->pval_off)[0]:
                !values.empty()&&values[0].is_number_integer()?values[0].get<int64_t>():-1;
            if(span<0||ids.empty()||elapsed<0||elapsed>st.turn) {warn("延迟触发信息不全");return;}
            auto due=st.turn+span-elapsed;
            if(due<st.turn+(phase==21))return;
            auto& q=phase==21?st.effect_timer_queue:st.end_turn_timer_queue;
            int i=0;
            while(i<q.n&&q.turn[i]!=due)++i;
            if(i==q.n)append(q.turn,q.n)=due;
            bool indirect=flag(x,"isFromEnchantEffect")||!str(x,"triggerItemId").empty()||!str(x,"triggerGimmickId").empty();
            for(auto& e:ids){
                int id=lookup(e);
                if(id<0)throw Error("未知延迟效果");
                append(q.ids[i],q.nids[i])=indirect?~id:id;
            }
            return;
        }
        if(!tr||(!en&&ids.empty())){warn("部分触发效果未还原");return;}
        auto& t=append(st.tes,st.n_tes);
        t.enchant_id=en?eid:-1;
        t.is_encore=flag(x,"isEncoreEnchant");
        t.trigger=tid;
        if(en)append(st.active_enchants,st.n_active_enchants)=eid;
        if(ids.empty()&&en){
            for(int i=0;i<en->n_eff;i++)append(t.effect_ids,t.n_effect_ids)=core->M->pool32[en->eff_off+i];
        }else for(const auto& e:ids){
            int key=lookup(e);
            if(key<0||BY(core.get(),0,key)<0)throw Error("主数据缺少触发效果");
            append(t.effect_ids,t.n_effect_ids)=key;
        }
        t.origin=!str(x,"triggerDrinkId").empty()?db.normal.sid_drink:
            str(x,"statusEnchantId").find("hif_memory")!=string::npos?db.normal.sid_memory:-1;
        t.installed_play_count=num(x,"installedPlayCount");
        t.limit_count=flag(x,"isCountLimited")?num(x,"count",-1):-1;
        t.limit_count_in_turn=num(x,"limitCountInTurn",-1);
        if(!t.limit_count_in_turn&&!flag(x,"isCountInTurnLimited"))t.limit_count_in_turn=-1;
        if(t.limit_count_in_turn>0)t.spent_in_turn=std::max<int64_t>(0,t.limit_count_in_turn-num(x,"limitCountInTurnRemain",t.limit_count_in_turn));
        itemCounts(st,t,x);
        t.remaining_turns=limited?turns:NONE;
        t.passing_turn_start=passing;
        t.status_change_fired_turn=NONE;
        auto& counters=field(x,"phaseCounts");
        t.phase_count=num(x,"phaseCount");
        if(phase==23||phase==25||phase==35||phase==59)
            t.phase_count=num(counters,to_string(phase).c_str(),t.phase_count);
        t.has_interval44=counters.contains("44");
        t.interval44_count=num(counters,"44");
        t.interval52_count=num(counters,"52");
        t.interval53_count=num(counters,"53");
        // GetTurnIntervalEffectList and GetEndTurnIntervalEffectList read
        // TriggerEffectStatusEffect.TurnCount, even when the stamina check
        // failed on earlier turns. PhaseCounts[22] may still be zero there.
        if((phase==21||phase==22||phase==43)&&elapsed>=0&&elapsed<=st.turn)
            t.interval22_origin=st.turn-elapsed;
        t.owner_card=-1;
        int n=int(num(x,"triggerCardNumber",-1)), cid=sid(x,"triggerCardId");
        if(slots.count(n))t.owner_card=slots.at(n);
        else if(cid>=0) for(auto [k,v]:slots)if(core->g.cards[v].produce_card_id==cid){
            if(t.owner_card>=0){t.owner_card=-1;warn("同名卡的触发来源不明确");break;}
            t.owner_card=v;
        }
    }

    void mission(const Json& x) {
        if(tops.mode.tower)return; // Tower ranks share trigger IDs; bind once below.
        auto& st=core->g.st;
        const auto& list=field(row,"refineMissions");
        const auto id=str(x,"triggerId");
        const Json* def=nullptr;
        int number=0,weight=0;
        const string missionId=str(x,"missionId");
        for(const auto& entry:list){
            const auto key=str(entry,"produceExamTriggerId");
            const auto n=num(entry,"number");
            if(key.empty()||(!id.empty()&&id!=key))continue;
            bool numbered=n>0&&n<=INT32_MAX&&(num(x,"missionId",-1)==n||missionId==to_string(n));
            if(id.empty()&&!numbered&&missionId!=key)continue;
            int match=numbered?2:1;
            if(match==weight){def=nullptr;continue;}
            if(match>weight){
                def=&entry;number=n>0&&n<=INT32_MAX?int(n):0;weight=match;
            }
        }
        if(!def&&tops.mode.active())tops.partial=true;
        auto tid=!id.empty()?db.id(id):def?sid(*def,"produceExamTriggerId"):-1;
        auto tr=trig_row(core.get(),tid);
        if(!tr||st.n_missions>=3||num(x,"achieveCount",-1)<0||num(x,"achieveCount")>INT32_MAX-4096){
            tops.partial=true;return;
        }
        for(int i=0;i<st.n_missions;++i){
            const auto& prior=tops.missions[i];
            // Refine groups actual achievement records by MissionId. Multiple
            // records for that same ID earn one reward, never several.
            if(def&&prior.number==number&&st.mission_trigger[i]==tid&&
               !missionId.empty()&&missionId==str(*def,"produceExamTriggerId")){
                auto hits=st.mission_hits[i]+num(x,"achieveCount");
                if(hits>INT32_MAX-4096)tops.partial=true;
                else st.mission_hits[i]=int(hits);
                return;
            }
            if((number&&prior.number==number)||(st.mission_trigger[i]==tid&&(!def||!number))){
                tops.partial=true;return;
            }
        }
        // Split-score missions have no predicate in a lesson. A missing
        // component must never abort the underlying score simulation.
        for(int j=0;j<tr->n_fst;++j){
            int64_t f=P64(core.get(),tr->fst_off)[j];
            if(f==60){
                // 052 tests the turn's actual consumption, even if HP was
                // subsequently restored. Missing legacy fields cannot prove zero.
                const auto need=num(def?*def:x,"thresholdTriggerCount");
                if(missingConsumption&&(need<1||num(x,"achieveCount")<need)){
                    tops.partial=true;
                    warn("本回合耗体未读全，无法核验零耗体任务",false);
                    return;
                }
            }
            if(f>=61&&f<=63){
                const char* key=f==61?"judgeParameterVocal":f==62?"judgeParameterDance":"judgeParameterVisual";
                if(tops.mode.lesson||!field(row,key).is_number_integer()){tops.partial=true;return;}
            }
        }
        int i=st.n_missions;
        append(st.mission_trigger,st.n_missions)=tid;
        st.mission_hits[i]=int(num(x,"achieveCount"));
        const auto& data=def?*def:x;
        auto threshold=num(data,"thresholdTriggerCount"),qty=num(data,"quantity");
        if(threshold<1||threshold>INT32_MAX||qty<0||qty>1000000){
            tops.partial=true;threshold=qty=0;
        }
        if(!field(data,"quantity").is_number_integer())tops.partial=true;
        auto& mission=tops.missions[i];
        mission={number>0?number:i+1,int(threshold),int(qty),num(data,"resourceType",-1),str(data,"resourceId")};
        // Different currencies have no shared exchange rate. Compare the
        // number of achieved goals instead of adding unlike quantities.
        for(int j=0;j<i&&threshold>0;++j){
            const auto& other=tops.missions[j];
            if(other.threshold>0&&(mission.resourceType<0||other.resourceType!=mission.resourceType||
                                    other.resourceId!=mission.resourceId))tops.mixedRewards=true;
        }
    }
    void status(const Json& x) {
        auto& g=core->g;
        auto& st=g.st;
        string kind=str(x,"class");
        kind.erase(0,kind.find_last_of('.')+1);
        if(auto i=kind.find("StatusEffect");i!=string::npos)kind.resize(i);
        int turns=int(num(x,"turn"));
        bool passing=flag(x,"isPassingTurnStart",true),limited=flag(x,"isTurnLimited",turns>0);
        int64_t fresh=passing?0:st.turn, expiry=limited?st.turn+turns-int(passing):INT32_MAX;
        int64_t val=num(x,"value",num(x,"count",num(x,"iconValue")));
        float ratio=float(val/1000.0);
        int src=BY(core.get(),0,sid(x,"fromExamEffectId"));
        int search=sid(x,"searchId");
        if(search<0&&src>=0)search=db.normal.effects[src].search;
        int64_t v1=src<0?0:db.normal.effects[src].v1;
        if(!field(x,"solverErrors").empty())warn("部分效果属性不完整");
        // Dispel takes the newest status UID across kinds. Preserve each
        // independent layer even when entries arrive out of installation order.
        const int debuff=kind=="LessonParameterMultipleDown"?155:kind=="BlockAddDown"?73:
            kind=="StaminaConsumptionAddFix"?84:kind=="StartTurnCardDrawDown"?115:
            kind=="BlockRestriction"?18:kind=="BlockAddDownFix"?107:kind=="StaminaConsumptionAdd"?69:
            kind=="BuffConsumptionAdd"?199:kind=="StaminaRecoverRestriction"?86:kind=="Slump"?114:
            kind=="ParameterDebuff"?106:kind=="StanceLock"?141:kind=="LessonDebuff"?105:kind=="Panic"?78:-1;
        int64_t uid=num(x,"uid",-1);
        if(debuff>=0||(kind=="SearchPlayCardLimit"&&search>=0)) {
            if(uid<0||uid>INT32_MAX)uid=st._debuff_seq+1;
            st._debuff_seq=std::max(st._debuff_seq,uid);
            auto& m=st.debuff_since;
            auto key=debuff>=0?db.normal.sid_debuff_kind[debuff]:-search-2;
            if(key!=-1&&std::find(m.key,m.key+m.n,key)==m.key+m.n){
                append(m.key,m.n)=key;m.val[m.n-1]=uid;
            }
        }
        if(kind=="TriggerEffect")trigger(st,x,turns,passing,limited);
        else if(kind=="TriggerMission")mission(x);
        else if(kind=="LessonBuff") {st.lesson_buff+=val;}
        else if(kind=="Review"){
            st.review+=val;
            if(field(x,"isPassingTurnStart").is_boolean())reviewPassing=passing;
        }
        else if(kind=="Aggressive") {st.aggressive+=val;}
        else if(kind=="FullPowerPoint") {st.full_power_point+=val;}
        else if(kind=="AntiDebuff") {st.anti_debuff+=val;}
        else if(kind=="Enthusiastic") {st.enthusiastic_buff+=val;if(turns>1)layer(st.enthusiastic_kept,{integer(turns-1),integer(val)});}
        else if(kind=="BlockAddDownFix") {st.block_add_down_fix+=val;}
        else if(kind=="StaminaConsumptionDownFix") {st.stamina_consumption_down_fix+=val;}
        else if(kind=="StaminaRecoverAdd") {st.stamina_recover_add+=val;st.stamina_recover_add_until_turn=expiry;st.has_stamina_recover_add_until_turn=1;}
        else if(kind=="StaminaConsumptionDown") {st.stamina_consumption_down=1;st.stamina_consumption_down_until_turn=expiry;}
        else if(kind=="StaminaConsumptionAdd") {st.stamina_consumption_add=1;st.stamina_consumption_add_until_turn=expiry;st.stamina_consumption_add_active_from_turn=st.turn;}
        else if(kind=="StaminaConsumptionDownAdd") {st.stamina_consumption_down_add=1;}
        else if(kind=="StaminaConsumptionAddDown") {st.stamina_consumption_add_down=1;}
        else if(kind=="StaminaRecoverRestriction") {st.stamina_recover_restriction=1;st.stamina_recover_restriction_until_turn=expiry;st.has_stamina_recover_restriction_until_turn=1;}
        else if(kind=="BuffConsumptionAdd") {st.buff_consumption_add=1;st.buff_consumption_add_until_turn=expiry;st.buff_consumption_add_active_from_turn=st.turn;}
        else if(kind=="BlockRestriction") {st.block_restriction=1;st.block_restriction_until_turn=expiry;}
        else if(kind=="BlockAddDown") {st.block_add_down=1;st.block_add_down_until_turn=expiry;st.has_block_add_down_until_turn=1;}
        else if(kind=="BlockAddDownRestriction") {st.block_add_down_restriction=1;}
        else if(kind=="Slump") {st.slump=1;st.slump_until_turn=expiry;st.has_slump_until_turn=1;}
        else if(kind=="ParameterDebuff") {st.gimmick_parameter_debuff=1;st.gimmick_parameter_debuff_until_turn=expiry;st.has_gimmick_parameter_debuff_until_turn=1;}
        else if(kind=="LessonBuffMultiple"||kind=="ReviewMultiple"){
            // Distinct timed statuses can expire together. Keep their float32
            // additions separate even after their remaining turns converge.
            const bool focus=kind=="LessonBuffMultiple";
            auto& layers=focus?st.lesson_buff_multiple_layers:st.review_multiple_layers;
            const auto until=limited?integer(expiry):real(std::numeric_limits<double>::infinity());
            bool combined=false;
            for(int i=0;!limited&&i<layers.n;++i){
                const auto& end=layers.v[i][1];
                if(end.tag!=1||!std::isinf(end.f))continue;
                auto& f=layers.v[i][0].f;
                f=f32_div(double(llround(f*1000.)+val),1000.);
                combined=true;break;
            }
            if(!combined)layer(layers,{real(ratio),until,optional(fresh)});
            tl_sum_total(&layers,focus?&st.lesson_buff_multiple:&st.review_multiple);
        }
        else if(kind=="LessonParameterMultiple") {st.lesson_parameter_multiple=float(st.lesson_parameter_multiple+ratio);
            st.has__lpm_status_seq=1;st.lesson_parameter_multiple_until_turn=std::max(st.lesson_parameter_multiple_until_turn,expiry);
            layer(st.lesson_parameter_multiple_layers,{real(ratio),integer(expiry),optional(fresh),integer(++st._lpm_status_seq),integer(val)});}
        else if(kind=="LessonParameterMultipleDown") {st.lesson_parameter_multiple_down=float(st.lesson_parameter_multiple_down+ratio);
            layer(st.lesson_parameter_multiple_down_layers,{real(ratio),
                limited?integer(expiry):real(std::numeric_limits<double>::infinity()),optional(fresh),integer(uid)});}
        else if(kind=="FullPowerLessonMultipleAdditive") {st.full_power_lesson_multiple_additive=float(st.full_power_lesson_multiple_additive+ratio);
            layer(st.full_power_lesson_multiple_additive_layers,{real(ratio),integer(expiry),optional(fresh)});}
        else if(kind=="ConcentrationLessonMultipleAdditive") {st.concentration_lesson_multiple_additive=float(st.concentration_lesson_multiple_additive+ratio);
            layer(st.concentration_lesson_multiple_additive_layers,{real(ratio),integer(expiry),optional(fresh)});}
        else if(kind=="ParameterBuff"){
            st.parameter_buff_remaining=std::max(0,turns);
            st.parameter_buff_until_turn=expiry;st.parameter_buff_passing_turn_start=passing;
        }else if(kind=="ParameterBuffMultiplePerTurn"){
            st.parameter_buff_multiple_per_turn=1;st.parameter_buff_multiple_until_turn=expiry;
            st.parameter_buff_multiple_fresh_turn=fresh?fresh:NONE;
        }else if(kind=="PlayableValueAdd"){
            if(field(row,"playableValueAddCount").is_null())st.playable_add_stock=std::max<int64_t>(0,val);
            st.playable_add_passing=passing;
        }else if(kind=="StanceLock"){st.stance_lock_turns=turns;st.stance_lock_passing_turn_start=passing;}
        else if(kind=="HandHold")g.d_is_hand_hold=1;
        else if(kind=="GetCardUpgrade")g.d_get_card_upgrade_count=val;
        else if(kind=="Panic"){
            if(!field(x,"turn").is_number_integer()||(limited&&turns<=0))
                throw Error("恐慌剩余回合未知，等待重新采集");
            st.has_panic_until_turn=1;
            st.panic_until_turn=limited?expiry:-1;
        }
        else if(kind=="SearchPlayCardLimit"){
            if(!search_row(core.get(),search)||field(x,"solverErrors").contains("turn")||
               (limited&&turns<=0))throw Error("出牌限制未能还原，等待重新采集");
            layer(st.play_card_limits,{integer(search),integer(limited?expiry:-1)});
        }
        else if(kind=="SearchPlayCardStaminaConsumptionChange"&&
                (!field(x,"count").is_number_integer()||field(x,"solverErrors").contains("value")))
            throw Error("出牌消耗未能还原，等待重新采集");
        else if(kind=="SearchPlayCardStaminaConsumptionChange"&&num(x,"count")>0){
            if(!search_row(core.get(),search))throw Error("无法识别出牌消耗变化的适用范围");
            if(!add_cost_change(&st,search,num(x,"value",v1),num(x,"count")))
                throw Error("出牌消耗变化的种类或次数超出模拟限制");
        }
        else if(kind=="PlayCountBuff"&&search_row(core.get(),search)&&num(x,"playCount",v1)>0)
            append(st.effect_play_count_buffs,st.n_effect_play_count_buffs)={search,num(x,"playCount",v1),num(x,"count",1),limited?expiry:-1};
        else if(kind=="StaminaReduceChange"){
            st.stamina_reduce_change=!flag(x,"isDisable");st.stamina_reduce_change_threshold=val;
        }else if(kind=="LessonParameterMultipleDependReviewOrAggressive"){
            st.lesson_parameter_multiple_depend_review_or_aggressive=1;
            st.has_lesson_parameter_multiple_depend_until_turn=1;st.lesson_parameter_multiple_depend_until_turn=expiry;
        }else if(kind=="ReviewTurnEndReduceLock")st.review_turn_end_reduce_lock_turn=turns;
        else if(kind=="FullPowerPointAdditive"){
            st.full_power_point_additive_permil+=val;
            layer(st.full_power_point_additive_layers,{integer(limited?turns:-1),integer(val),integer(passing)});
        }else if(kind=="EnthusiasticAdditive")
            layer(st.enthusiastic_additive_layers,{integer(val),optional(limited?expiry:0),integer(fresh)});
        else if(kind=="StartTurnCardDrawDown")layer(st.card_draw_down_layers,{integer(val),integer(limited?expiry:-1),optional(fresh),integer(uid)});
        else if(kind=="LessonDebuff"){
            st.lesson_debuff+=val;layer(st.lesson_debuff_layers,{integer(val),integer(limited?expiry:-1)});
        }else if(kind=="StaminaConsumptionAddFix"){
            st.stamina_consumption_add_fix+=val;
            layer(st.stamina_consumption_add_fix_layers,{integer(val),
                limited?integer(expiry):real(std::numeric_limits<double>::infinity()),optional(fresh),integer(uid)});
        }else if(kind=="ReviewCountAdd"){
            st.review_count_add+=val;st.has_review_count_add_until_turn=1;
            st.review_count_add_until_turn=std::max(st.review_count_add_until_turn,expiry);
            layer(st.review_count_add_layers,{integer(val),integer(expiry),integer(fresh)});
        }else if(kind=="ReviewAdditiveFix"){st.review_additive_fix+=val;if(limited)warn("好印象限时效果仅供参考");}
        else if(kind=="Metamorphose"&&x.contains("beforeTurnCount")){
            st.meta_before_turns=num(x,"beforeTurnCount");st.meta_stage=flag(x,"isAfter",st.turn>st.meta_before_turns)?2:1;
        }else{
            static const string gains[]={"LessonBuffAdditive","ParameterBuffAdditive","AggressiveAdditive","ReviewAdditive",
                "LessonBuffAdditiveFix","AggressiveAdditiveFix","EnthusiasticMultiple","ParameterBuffAdditiveFix"};
            int k=0;while(k<8&&kind!=gains[k])++k;
            if(k==8){warn("未还原状态 "+kind);return;}
            auto& t=st.timed_gain_layers;
            int name=db.normal.sid_tg[k],i=0;
            while(i<t.n&&t.name[i]!=name)++i;
            if(i==t.n)append(t.name,t.n)=name;
            int j=t.nl[i];
            append(t.value[i],t.nl[i])=k<4?real(val/1000.0):integer(val);
            t.expire[i][j]=limited?expiry:NONE;t.fresh[i][j]=fresh;tg_recompute(core.get(),i);
        }
    }
    void addCard(int z,int n,int parent=0) {
        auto& g=core->g;
        const auto& x=field(row,"cards").at(to_string(n));
        int slot=g.n_cards;
        if(!slots.emplace(n,slot).second)throw Error("牌区有重复卡牌");
        auto& c=append(g.cards,g.n_cards);
        append(g.zone[z],g.zone_n[z])=int16_t(slot);
        c.number.n=c.guid.n=n;
        c.produce_card_id=sid(x,"id");
        int up=c.current_upgrade_count=int(num(x,"up"));
        if(up<0||up>30)throw Error("未知强化等级");
        auto def=card_row(core.get(),c.produce_card_id,up);
        if(!def)def=card_row(core.get(),c.produce_card_id,0);
        if(!def)throw Error("缺少技能卡 "+str(x,"id"));
        c.play_move_position_type=def->move_pos;
        c.has_customizes=c.has_origin_type=c.has_is_initial=1;
        c.grave_source=c.play_trigger_id=c.type9_moved=c.card_status_enchant=c.force_pays_cost=-1;
        c.is_end_turn_lost=flag(x,"isEndTurnLost");
        c.panic_stamina_fix=c.panic_stamina_until_turn=NONE;
        if(flag(x,"hasPanicStaminaFix")){
            const auto cost=num(x,"panicStaminaFix",-1),until=num(x,"panicStaminaUntilTurn",-1);
            if(cost<0||cost>INT32_MAX||until!=g.st.turn)
                throw Error("临时出牌费用未知，等待重新采集");
            c.has_panic_stamina_fix=c.has_panic_stamina_until_turn=1;
            c.panic_stamina_fix=cost;c.panic_stamina_until_turn=until;
        }
        c.fusion_top1=parent;
        int group=int(num(x,"plan4GroupType"));if(group>0&&group<=4)c.p4_group=group;
        if(flag(x,"isMoveProduceExamEffectUseInTurn"))g.d_move_fired[slot/64]|=uint64_t(1)<<(slot%64);
        for(int back=0;back<2;++back){
            auto& ids=field(x,back?"customizeOtherSideIdList":"produceCardCustomizeIdList");
            auto& lv=field(x,back?"customizeOtherSideCountList":"customizeCountList");
            for(size_t i=0;i<lv.size();++i)if(lv[i].is_number_integer()&&lv[i].get<int>()>0){
                if(i>=ids.size()||lookup(ids[i])<0){warn("定制信息不完整");continue;}
                append(c.customize_id,c.n_customizes)=lookup(ids[i]);
                c.customize_count[c.n_customizes-1]=lv[i].get<int>();
            }
        }
        c.is_initial=flag(x,"isInitial",flag(x,"isInitialRaw"));
        for(const auto& v:field(x,"supportUpgradeIdList")){
            if(c.n_support_upgrade_ids>=GKMS_MAX_SUPPORT_UP){supportGap=true;break;}
            append(c.support_upgrade_ids,c.n_support_upgrade_ids)=lookup(v);
        }
        // Support upgrades expire when the card leaves the hand. If the
        // ID list is truncated, keep the measured layer count and use -1
        // only as an unknown source. Do not turn it into a permanent upgrade.
        const auto& errors=field(x,"solverErrors");
        if(errors.contains("baseUpgradeCount")||errors.contains("tmpUpgradeCount"))supportGap=true;
        const int64_t tmp=num(x,"tmpUpgradeCount");
        const int64_t base=num(x,"baseUpgradeCount",up-std::clamp<int64_t>(tmp,0,up)-c.n_support_upgrade_ids);
        if(tmp>=0&&tmp<=up&&base>=0&&base<=up-tmp&&up-base-tmp<=GKMS_MAX_SUPPORT_UP){
            const int layers=int(up-base-tmp);
            if(c.n_support_upgrade_ids!=layers)supportGap=true;
            while(c.n_support_upgrade_ids<layers)append(c.support_upgrade_ids,c.n_support_upgrade_ids)=-1;
            c.n_support_upgrade_ids=layers;
            c.base_upgrade_count=int(base);
            c.temporary_upgrade_count=int(tmp);
        }else{
            supportGap=true;
            c.n_support_upgrade_ids=std::min(c.n_support_upgrade_ids,up);
            c.temporary_upgrade_count=int(std::clamp<int64_t>(tmp,0,up-c.n_support_upgrade_ids));
            c.base_upgrade_count=up-c.temporary_upgrade_count-c.n_support_upgrade_ids;
        }
        auto& grows=field(x,"affectGrowEffectIdList");
        for(auto& v:grows.empty()?field(x,"growEffectIdList"):grows){
            if(BY(core.get(),6,lookup(v))<0)warn("未识别卡牌成长");
            else {c.has_grows=1;append(c.grows,c.n_grows)=lookup(v);}
        }
        auto& cs=field(x,"cardStatus");
        if(!str(cs,"id").empty()){
            int id=sid(cs,"id");
            if(id<0)warn("卡牌持有效果未知");
            else {
                c.has_card_status_enchant=c.has_enchant_fired=1;c.card_status_enchant=id;c.enchant_fired=num(cs,"spendCount");
                const auto* spec=card_enchant_spec(core.get(),id);
                const auto* trigger=spec?trig_row(core.get(),spec->trigger):nullptr;
                const char* phase=trigger&&trig_has_phase(core.get(),trigger,23)?"23":
                    trigger&&trig_has_phase(core.get(),trigger,35)?"35":nullptr;
                if(phase){
                    const auto progress=num(field(cs,"phaseCounts"),phase,-1);
                    if(progress>=0&&progress<=INT32_MAX){
                        c.has_stance_count_base=1;
                        c.stance_count_base=progress;
                    }else if(field(cs,"solverErrors").contains("phaseCounts")||
                             (phase[0]=='2'&&g.st.play_count>0)){
                        phaseGap=true;
                        warn("卡牌成长进度未读全，强化时机为预估");
                    }
                }
            }
        }
        if(!field(x,"solverErrors").empty())warn("卡牌属性不完整");
    }
    void restoreTurnStart() {
        auto& g=core->g;
        auto& st=g.st;
        const auto& start=field(row,"currentTurnHandCardList");
        const auto& hand=field(row,"hand");
        const auto& statuses=field(row,"currentTurnStartStatusList");
        // Only the opening hand has authoritative instance numbers. A card's
        // position, upgrades and even its zone can change later in this turn.
        struct Opening {
            int64_t game=-1,seed=-1,turn=-1,played=-1,review=0,session=-1;
            Json cards,numbers;
        };
        static thread_local Opening saved;
        const auto game=num(row,"game",-1),seed=num(row,"seed",-1);
        const auto played=st.play_count-st.turn_play_count;
        if(game<0||seed<0||game!=saved.game||seed!=saved.seed||st.turn!=saved.turn||
           played!=saved.played||start!=saved.cards||num(row,"session",-1)!=saved.session)saved=Opening{};
        auto matches=[&](const Json& item,const Card& card){
            if(card.produce_card_id!=sid(item,"id"))return false;
            const auto up=num(item,"upgradeCount");
            if(card.current_upgrade_count!=up&&card.current_upgrade_count-card.temporary_upgrade_count!=up)return false;
            const auto& expected=field(item,"customizeCountList");
            const auto& actual=field(field(field(row,"cards"),to_string(card.number.n).c_str()),"customizeCountList");
            if(expected.is_array()&&actual.is_array()&&expected!=actual){
                // A temporary upgrade may add empty customization slots.
                for(size_t i=0;i<std::max(expected.size(),actual.size());++i)
                    if((i<expected.size()?expected[i]:Json(0))!=(i<actual.size()?actual[i]:Json(0)))return false;
            }
            return true;
        };
        const auto& boundary=field(row,"turnOpeningInstances");
        // The client saves the hand after phase-5 auto plays. Bind by captured
        // instance position, not by localized name or a guessed deck order.
        if(start.is_array()&&boundary.is_array()&&boundary.size()==start.size()){
            std::unordered_set<int> bound;
            bool valid=true;
            for(size_t i=0;i<boundary.size();++i){
                auto& id=boundary[i];
                if(!id.is_number_integer()||id<=0||id>INT32_MAX){valid=false;break;}
                int n=id.get<int>();
                if(!slots.count(n)||!bound.insert(n).second||
                   g.cards[slots.at(n)].produce_card_id!=sid(start[i],"id")){valid=false;break;}
            }
            if(valid){
                if(saved.numbers.is_null()||saved.numbers!=boundary)
                    saved={game,seed,st.turn,played,st.review,num(row,"session",-1),start,boundary};
                openingBound=true;
            }else turnIdentityGap=true;
        }
        bool opening=(st.turn_play_count==0||flag(row,"afterAutomaticOnly"))&&hand.is_array()&&
                     (!start.is_array()||hand.size()==start.size());
        if(opening&&start.is_array())for(size_t i=0;i<start.size();++i)
            if(!matches(start[i],g.cards[g.zone[Z_HAND][i]])){opening=false;break;}
        if(opening&&saved.numbers.is_null())saved={game,seed,st.turn,played,st.review,num(row,"session",-1),start,hand};
        st.n_turn_start_hand_numbers=0;
        auto remember=[&](const Card& card){append(st.turn_start_hand_numbers,st.n_turn_start_hand_numbers)=card.number;};
        if(saved.numbers.is_array()){
            for(const auto& number:saved.numbers){
                auto it=slots.find(number.get<int>());
                if(it!=slots.end())remember(g.cards[it->second]);
                else warn("回合初卡牌实例已离开牌区");
            }
        }else{
            // Joining mid-turn, do not guess a duplicate by deck order or
            // substitute the current hand for cards already played.
            bool used[GKMS_MAX_CARDS]{};
            for(const auto& item:start){
                int found=-1;
                for(int i=0;i<g.n_cards;++i)if(!used[i]&&matches(item,g.cards[i])){
                    if(found>=0){found=-2;break;}
                    found=i;
                }
                if(found<0){turnIdentityGap=true;warn(found==-2?"回合初同名卡实例不明确":"初始手牌不完整");continue;}
                used[found]=true;
                remember(g.cards[found]);
            }
            if(!start.is_array())warn("初始手牌不完整");
        }
        // Spending the last Review removes that instance. A new one created
        // on the same turn has not passed turn start, even if the old one did.
        st.review_turn_start=0;
        if(st.review<=0)return;
        if(reviewPassing>=0){
            if(reviewPassing)st.review_turn_start=saved.review>0?saved.review:st.review;
            return;
        }
        if(statuses.is_array()&&std::all_of(statuses.begin(),statuses.end(),[](const Json& v){return v.is_string();})){
            for(const auto& v:statuses)if(v.get_ref<const string&>().rfind("Review:",0)==0){
                st.review_turn_start=saved.review>0?saved.review:st.review;
                break;
            }
        }else if(saved.numbers.is_array())st.review_turn_start=saved.review;
        else warn("回合初好印象状态未知");
    }
    // Older clients report total stance changes including automatic transitions.
    // Keep only one decision's possible successors. An observation must match the
    // actual action, scoreboard, RNG, stance and enchant triggers before use.
    int64_t directLow=0,directHigh=0;
    const char* directSource="game";
    int confirmedCard=-1;
    struct Boundary {
        int64_t turn,played,score,hp,block,total,type,stage;
        uint32_t rng;
        std::vector<int> hand,drinks;
        std::vector<std::pair<int,int>> triggers;
        explicit Boundary(const Core& c) {
            const auto& g=c.g;const auto& s=g.st;
            turn=g.s_turn;played=s.play_count;score=s.score;hp=s.stamina;block=s.block;
            total=s.stance_change_count;type=s.idol_status_type;stage=s.idol_status_step_count;rng=g.rng;
            for(int i=0;i<g.zone_n[Z_HAND];++i)hand.push_back(g.cards[g.zone[Z_HAND][i]].number.n);
            std::sort(hand.begin(),hand.end());
            drinks.assign(g.drinks,g.drinks+g.n_drinks);
            for(int i=0;i<g.n_cards;++i){
                const auto& card=g.cards[i];
                if(!card.number.g&&card.has_card_status_enchant)
                    triggers.emplace_back(card.number.n,int(card.enchant_fired));
            }
            std::sort(triggers.begin(),triggers.end());
        }
        bool matches(const Boundary& b)const {
            return turn==b.turn&&played==b.played&&score==b.score&&hp==b.hp&&block==b.block&&
                total==b.total&&type==b.type&&stage==b.stage&&rng==b.rng&&hand==b.hand&&
                drinks==b.drinks&&triggers==b.triggers;
        }
    };
    void restoreDirect(){
        auto& st=core->g.st;
        struct Option {Boundary state;int64_t direct;int card;};
        struct Tracking {
            int64_t game=-1,seed=-1,session=-1;
            std::weak_ptr<const Data> data;
            std::vector<Option> options;
            std::vector<int> original;
        };
        static thread_local Tracking track;
        const auto game=num(row,"game",-1),seed=num(row,"seed",-1),session=num(row,"session",-1);
        const bool identified=game>=0&&seed>=0;
        const bool same=identified&&track.game==game&&track.seed==seed&&track.session==session&&track.data.lock()==release;
        if(!same){
            track={game,seed,session,release,{},{}};
            for(const auto& it:slots)track.original.push_back(it.first);
        }
        auto total=st.stance_change_count;
        directLow=directHigh=st.direct_stance_change_count;
        bool sensitive=false;
        if(!field(row,"directStanceChangeCount").is_number_integer()){
            directSource="total";
            for(auto& it:slots){
                const auto& card=field(row,"cards").at(to_string(it.first));
                const auto& cs=field(card,"cardStatus");
                if(str(cs,"produceExamTriggerId")!="e_trigger-exam_stance_change_count_interval-3")continue;
                const auto phase=num(field(cs,"phaseCounts"),"35",-1);
                if(phase>=0&&phase<=INT32_MAX)continue; // Exact local progress supersedes an inferred global counter.
                const auto spent=num(cs,"spendCount",-1);
                if(spent<0||spent>=num(cs,"triggerCount",3)||spent>total/3)continue;
                if(flag(card,"isGenerated")||std::find(track.original.begin(),track.original.end(),it.first)==track.original.end()){
                    warn("生成牌的姿态强化次数待确认");continue;
                }
                const int64_t lo=3*spent,hi=std::min<int64_t>(total,lo+2);
                if(sensitive&&(lo>directHigh||hi<directLow)){warn("姿态强化次数不一致");continue;}
                directLow=sensitive?std::max(directLow,lo):lo;
                directHigh=std::min(directHigh,hi);
                sensitive=true;directSource="interval";
            }
        }
        const Boundary here(*core);
        int64_t lo=-1,hi=-1;
        const auto logged=num(row,"lastLoggedCardInstance",-1);
        const auto actual=logged>0 ? logged :
            (here.played>0 && num(row,"lastPlayedAtCount",-1)==here.played ?
                num(row,"lastPlayedInstance",-1) : -1);
        if(same)for(const auto& o:track.options){
            if(!here.matches(o.state)||(o.card>0&&actual>0&&actual!=o.card))continue;
            if(confirmedCard<0)confirmedCard=o.card;
            else if(confirmedCard!=o.card)confirmedCard=0;
            if(!sensitive||o.direct<directLow||o.direct>directHigh)continue;
            lo=lo<0?o.direct:std::min(lo,o.direct);hi=std::max(hi,o.direct);
        }
        if(lo>=0){directLow=lo;directHigh=hi;directSource="observed";}
        // In a cold start the exact count may be unobservable. Do not award
        // a premature trigger by always taking the upper bound.
        st.direct_stance_change_count=directHigh==total ? total : directLow+(directHigh-directLow)/2;
        if(directLow!=directHigh)warn("直接姿态次数待确认，强化时机为预估",false);
        track.options.clear();
        if(!identified||!field(row,"examCardPlayCount").is_number_integer())return;
        if(!sensitive&&here.triggers.empty()&&row.contains("lastPlayedInstance"))return;
        int32_t actions[32]{};
        const int count=legal_actions(core.get(),actions);
        auto trial=std::make_unique<Core>();
        auto log=std::make_unique<BindLog>();
        for(auto d=directLow;d<=directHigh;++d){
            track.options.push_back({here,d,confirmedCard});
            for(int i=0;i<count;++i){
                const int kind=actions[i]>>8,slot=actions[i]&255;
                *trial=*core;trial->g.st.direct_stance_change_count=d;trial->blog=log.get();
                log->n_events=log->n_selects=log->overflow=0;
                if(session_step(trial.get(),kind,slot)||trial->unsup||log->overflow||trial->g.s_finished)continue;
                const int card=kind==0?core->g.cards[core->g.zone[Z_HAND][slot]].number.n:0;
                track.options.push_back({Boundary(*trial),trial->g.st.direct_stance_change_count,card});
            }
        }
    }
    explicit Position(const Json& r):row(checked(r)),conditions(conditionBook().read(row)),tops(row) {
        tops.limits=conditions.options;
        if(auto why=conditions.invalid();!why.empty())throw Error(why);
        SOLVER_STAGE("restore","apply_state");
        const auto setting=str(row,"settingId");
        bool refine=tops.mode.active()||setting=="p_exam_setting-refine_global";
        core->M=refine?&db.refine:&db.normal;
        if(tops.mode.active()&&setting!="p_exam_setting-refine_global")
            warn("按 TOPS 模式恢复体力规则，未核实考试配置");
        core->R=&rd;
        auto& g=core->g;
        auto& st=g.st;
        st=*db.initial;
        g.magic=GKMS_MAGIC;g.version=GKMS_LAYOUT_VERSION;
        g.round_seed=uint32_t(num(row,"seed"));g.rng=uint32_t(num(row,"random",num(row,"randomState",g.round_seed)));
        auto validRng=[](const Json& v){return v.is_number_integer()&&v>=0&&v<=UINT32_MAX;};
        randomGap=!validRng(field(row,"random"))&&!validRng(field(row,"randomState"));
        if(randomGap)warn("随机状态未知，洗牌结果可能偏离");
        else if(!validRng(field(row,"random")))g.rng=field(row,"randomState").get<uint32_t>();
        g.s_turn=g.d_current_turn=st.turn=num(row,"turn");
        st.extra_turns=num(row,"extraTurn");
        st.limit_turn=rd.limit_turn=num(row,"limitTurn",st.turn+num(row,"remainTurn")-1-st.extra_turns);
        if(st.turn<1||rd.limit_turn<1||st.turn>rd.limit_turn+st.extra_turns)throw Error("等待出牌");
        restoreCompetition();
        if(competition.partial&&tops.limits.constrained())throw Error("换人前无法核实整场结算条件");
        g.d_initialized=g.d_has_turn_parameter_types=g.d_has_pending_move=st._exam_start_dispatched=1;
        g.d_hold_limit=2;g.d_hand_limit=5;g.d_turn_start_distribute=3;
        g.p_stamina=st.stamina=num(row,"stamina");g.p_max_stamina=st.max_stamina=num(row,"maxStamina",st.stamina);
        st.plan_type=num(row,"planType",1);st.idol_status_type=int(num(row,"idolStatusType"));
        int pt=int(num(row,"currentParameterType"));
        auto& colours=field(row,"turnTargetStatusParameterTypeList");
        if((pt<1||pt>3)&&colours.size()>=size_t(st.turn))pt=colours[st.turn-1].get<int>();
        if(pt<1||pt>3){pt=1;warn("当前属性未知");}
        g.d_current_parameter_type=st.current_parameter_type=pt;
        for(auto& v:colours){
            int p=v.is_number_integer()?v.get<int>():pt;
            if(g.d_n_turn_parameter_types==32) {warn("回合属性表超出容量");break;}
            append(g.d_turn_parameter_types,g.d_n_turn_parameter_types)=(p>=1&&p<=3?p:pt);
        }
        if(!g.d_n_turn_parameter_types)append(g.d_turn_parameter_types,g.d_n_turn_parameter_types)=pt;
        if(st.turn<=g.d_n_turn_parameter_types)g.d_turn_parameter_types[st.turn-1]=pt;
        rd.tier_mask=db.tiers;rd.idol_enchants=db.unique;rd.n_idol_enchants=db.uniqueCount;
        rd.play_move_position_type_enabled=rd.select_greedy=1;
        const bool lesson=tops.mode.course();
        if(lesson){if(colours.size()<=1){rd.has_cfg_pt=1;rd.cfg_pt=pt;}}
        else{
            int i=0;
            for(auto k:{"vocalBonusPermil","danceBonusPermil","visualBonusPermil"}){
                rd.has_permil[++i]=1;rd.permil[i]=num(row,k);
                if(!rd.permil[i]){warn("审查倍率不完整");rd.permil[i]=1000;}
            }
            if(g.d_n_turn_parameter_types<st.limit_turn)warn("后续回合属性不完整");
        }
        const auto cap=num(row,"limitBorder",-1);
        if(flag(row,"hasLimit",lesson)&&cap>0&&cap<=INT32_MAX){
            // The client truncates each score delta before applying the
            // next effect. A battle cap grants no remaining-lesson stamina.
            rd.has_score_cap=1;rd.score_cap=st.score_limit=cap;
            st.has_score_limit=1;
        }else if(flag(row,"hasLimit")&&(cap<0||cap>INT32_MAX))warn("得分上限未读全");
        auto stage=str(row,"gimmickGroupId");
        if(stage.empty())stage=str(row,"produceExamGimmickEffectGroupId");
        if(!db.stages.contains(stage))for(auto& v:field(row,"gimmickList"))if(db.stages.contains(str(v,"id"))){stage=str(v,"id");break;}
        if(db.stages.contains(stage))for(auto& v:db.stages.at(stage)){
            effects.push_back({v[0].get<int>(),v[1].get<int>(),v[2].get<int>(),v[3].get<int>(),v[4].get<int64_t>(),
                v[5].get<int>(),v[6].get<int>(),v[7].get<int>(),v[8].get<int>()});
        }else if(!stage.empty()||!field(row,"gimmickList").empty())warn("考试机关未匹配");
        rd.n_gimmick_rows=int(effects.size());rd.gimmick_rows=effects.data();
        restoreEquipment();
        int i=0;
        for(auto& v:field(row,"drinkList")){
            ++i;if(v.is_null())continue;
            int key=sid(v,"id");if(BY(core.get(),5,key)<0)throw Error("未知饮料");
            bottles.push_back(i);append(g.drinks,g.n_drinks)=key;
        }
        st.score=num(row,"judgeParameter");
        st.score_vocal=num(row,"judgeParameterVocal");
        st.score_dance=num(row,"judgeParameterDance");
        st.score_visual=num(row,"judgeParameterVisual");
        st.block=num(row,"block");
        st.addition_block=num(row,"currentTurnTotalBlock");
        st.consumed_stamina=num(row,"totalConsumeStamina");
        const auto consumed=num(row,"currentTurnTotalConsumeStamina",-1);
        missingConsumption=consumed<0||consumed>INT32_MAX||field(row,"solverErrors").contains("currentTurnTotalConsumeStamina");
        st.turn_consumed_stamina=missingConsumption?0:consumed;
        st.current_turn_total_add_parameter=num(row,"currentTurnTotalAddParameter");
        st.turn_play_count=num(row,"turnCardPlayCount");
        st.play_count=num(row,"examCardPlayCount");
        st.block_consumption_sum=num(row,"blockConsumptionSumCount");
        st.full_power_point_sum=num(row,"fullPowerPointGetSumCount");
        st.review_consumption_sum=num(row,"reviewConsumptionSumCount");
        st.stance_change_count=num(row,"stanceChangeCount");
        st.concentration_change_count=num(row,"stanceConcentrationChangeCount");
        st.preservation_change_count=num(row,"stancePreservationChangeCount");
        st.full_power_change_count=num(row,"stanceFullPowerChangeCount");
        st.idol_status_step_count=num(row,"idolStatusStep");
        st.direct_stance_change_count=num(row,"directStanceChangeCount",st.stance_change_count);
        if(st.stance_change_count<0||st.stance_change_count>1000000||
           st.direct_stance_change_count<0||st.direct_stance_change_count>st.stance_change_count)
            throw Error("姿态计数异常，等待重新读取");
        st.turn_playable_base=!flag(row,"isTurnCardPlayEnd");
        st.playable_add_stock=std::max<int64_t>(0,num(row,"playableValueAddCount"));
        st.playable_add_passing=st.playable_add_stock&&!st.turn_play_count;
        int zone=0;
        for(auto k:{"deck","hand","grave","hold","lost","remove"}){
            for(auto& v:field(row,k))addCard(zone,v.get<int>());
            ++zone;
        }
        if(g.n_cards==0||g.zone_n[Z_HAND]>8||g.zone_n[Z_HAND]+g.n_drinks>=S_MAXA)throw Error("牌区超出支持范围");
        rd.synchro=st.plan_type==5;
        for(auto& v:field(row,"hand")){
            int n=v.get<int>();auto& card=field(row,"cards").at(to_string(n));
            const int top=slots.at(n);
            int count=1;
            for(auto& child:field(card,"fusionChildren"))if(child!=n){
                if(!child.is_number_integer()||child<=0||child>INT32_MAX||slots.count(child.get<int>()))
                    throw Error("融合成员实例冲突");
                addCard(Z_FUSED,child.get<int>(),top+1);++count;
            }
            if(num(card,"fusion",count)!=count)throw Error("融合成员未读全");
            if(count>1||g.cards[top].p4_group)rd.synchro=1;
        }
        if(rd.synchro){
            const auto& delta=field(row,"fusionLimitDelta");
            if(!delta.is_array()||delta.size()!=4)fusionGap=true;
            else for(int j=0;j<4;++j){
                if(!delta[j].is_number_integer()||delta[j]<INT32_MIN||delta[j]>INT32_MAX)fusionGap=true;
                else st.fusion_delta[j]=delta[j].get<int>();
            }
            if(fusionGap)warn("融合上限变化未读全");
        }
        // The client's play log is authoritative, including a known empty log.
        // Legacy captures may have only the instance that was played.
        auto category=num(row,"lastPlayedCategory");
        if(!flag(row,"lastPlayedKnown")&&category==0){
            const auto logged=num(row,"lastLoggedCardInstance",-1);
            // Legacy category-only recordings have no count binding. Never
            // apply a bound instance from a different action.
            const auto prev=logged>0 ? logged :
                (!row.contains("lastPlayedAtCount") || num(row,"lastPlayedAtCount",-1)==st.play_count ?
                    num(row,"lastPlayedInstance",-1) : -1);
            auto it=slots.find(int(prev));
            if(prev>0&&prev<=INT32_MAX&&it!=slots.end()){
                const auto& prevCard=g.cards[it->second];
                category=num(field(field(row,"cards"),to_string(prev).c_str()),"category");
                if(!category)if(auto def=card_row(core.get(),prevCard.produce_card_id,prevCard.current_upgrade_count))
                    category=def->category;
            }
        }
        if(category==1||category==2)st.last_played_card_category=category;
        for(auto& x:field(row,"statusList"))if(x.is_object())status(x);
        tops.tower.restore(*core,db,row,tops.mode);
        if(tops.mode.active()){
            if(tops.mode.audition&&!tops.mode.canCarry()&&!tops.mode.finalExam())
                warn("TOPS 节数未知，自动目标按最高分搜索",false);
            if(!field(row,"refineMissions").is_array()||
               field(row,"refineMissions").size()!=size_t(st.n_missions)||
               field(row,"solverErrors").contains("refineMissions"))tops.partial=true;
            if(tops.partial)warn("TOPS 任务未完全核验，仅计算已知收益",false);
        }
        restoreTurnStart();
        st.playable=st.turn_playable_base+st.playable_add_stock;
        st.turn_playable_start=st.playable+st.turn_play_count;
        st.turn_playable_adds=std::max<int64_t>(0,st.turn_playable_start-1);
        auto packed=std::make_unique<GkmsState>(g);
        core_import(core.get(),packed.get(),core->M,&rd);
        core->battle_cap=rd.has_score_cap&&!lesson;
        core->reserved_drinks=conditions.reserved();
        if(conditions.ambiguous)warn("饮料顺序无法确认，已保留有歧义的饮料",false);
        restorePoolFilters();
        if(missingConsumption)core->missing_consumption_turn=st.turn;
        if(lesson){
            const auto step=num(row,"stepType");
            if(step>0&&step<=INT32_MAX)core->lesson_step_type=int(step);
            const auto border=num(row,"clearBorder",-1);
            if((step==3||step==6||step==9)&&border>=0){
                st.has_oikomi_threshold=1;
                st.oikomi_threshold=border;
            }
        }
        for(const auto& [number,slot]:slots){
            const auto count=num(field(row,"cards").at(to_string(number)),"playCount",-1);
            if(count>0)mark_slot(core->played_slots,slot);
            if(count>=0||!g.st.n_tes)continue;
            const auto& card=core->res[slot];
            for(int i=0;i<card.n_play;++i)if(card.play[i].once){
                const auto* effect=eff_ptr(core.get(),card.play[i].effect);
                if(effect&&once_play_effect_done(core.get(),slot,effect)){
                    mark_slot(core->played_slots,slot);
                    break;
                }
            }
        }
        if(supportGap)warn("支援卡未读全，随机判定和后续牌序可能偏离");
        if(itemGap)warn("P 道具未读全，触发次数待核实");
        const auto& issues=field(row,"solverErrors");
        for(auto it=issues.begin();it!=issues.end();++it){
            if(it.key()=="towerRanks"||it.key()=="refineMissions")continue;
            warn("部分局面属性读取失败");break;
        }
        if(row.contains("collectionReads")){
            for(const auto key:{"limitTurn","currentParameterType","examCardPlayCount","turnCardPlayCount",
                    "playableValueAddCount","maxStamina","block","stepType","planType","extraTurn"})
                if(!field(row,key).is_number_integer())warn("对局参数未读全");
            for(const auto key:{"currentTurnHandCardList","currentTurnStartStatusList","turnTargetStatusParameterTypeList"})
                if(!field(row,key).is_array())warn("回合信息未读全");
        }
        restoreDirect();
    }
};

static double nowSec(){return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();}
// MainWheel accepts a plain clock callback. Expire the current batch as soon
// as the player changes the hand or disables the solver.
static thread_local const std::function<bool()>* activeRequest=nullptr;
static double searchClock(){
    return activeRequest && !(*activeRequest)()?std::numeric_limits<double>::infinity():nowSec();
}
static string title(const Position& p,const Core& c,int index) {
    auto& card=c.g.cards[c.g.zone[Z_HAND][index]];
    auto& id=p.db.label(card.produce_card_id);
    auto& observed=field(field(p.row,"cards"),to_string(card.number.n).c_str());
    auto shortName=(!card.number.g&&str(observed,"id")==id&&num(observed,"up")==card.current_upgrade_count)?
        str(observed,"name"):string();
    if(shortName.empty())shortName=str(p.db.names,(id+"/"+to_string(card.current_upgrade_count)).c_str());
    return shortName.empty()?id:shortName;
}
static string action(const Position& p,const Core& c,int kind,int idx) {
    if(kind==2)return "跳过";
    if(kind==1){
        int id=c.g.drinks[idx];
        for(auto& v:field(p.row,"drinkList"))if(p.sid(v,"id")==id&&!str(v,"name").empty())return "使用「"+str(v,"name")+"」";
        return "使用饮料";
    }
    return "出第 "+to_string(idx+1)+" 张「"+title(p,c,idx)+"」";
}
// Label the instance before the selected effect modifies it. The text is
// for the player only. Binding and equivalence always use instance data.
static string selectionTrait(const Position& p,const CardNo& n){
    if(n.g)return {};
    const auto& card=field(field(p.row,"cards"),to_string(n.n).c_str());
    const auto& active=field(card,"affectGrowEffectIdList");
    int64_t focus=0,count=0,score=0;
    for(const auto& key:active.empty()?field(card,"growEffectIdList"):active){
        const int id=p.lookup(key),i=BY(p.core.get(),6,id);
        if(i<0)continue;
        const auto& g=p.core->M->grows[i];
        if(g.type==18)focus+=g.value;
        if(g.type==3||g.type==4)count+=g.type==3?g.value:-g.value;
        if(g.type==1||g.type==2)score+=g.type==1?g.value:-g.value;
    }
    string line;
    auto show=[&](const char* label,int64_t v){
        if(!v)return;
        if(!line.empty())line+="·";
        line+=label;if(v>0)line+="+";
        line+=to_string(v);
    };
    show("集中",focus);show("次数",count);show("得分",score);
    return line;
}
// GetCurrentTargetCommand reads queue[0]. While a picker is open the
// client may already have removed its command. Bind a following, non-pick
// command only to its own preceding selection in this exact effect list.
struct SelectionSequence {
    int drink=-1,card=0;
    string item;
    int64_t uid=-1;
    std::vector<int> effects;

    static SelectionSequence action(Core* c,int kind,int index){
        SelectionSequence seq;
        if(kind==1&&index>=0&&index<c->g.n_drinks){
            seq.drink=c->g.drinks[index];
            const int di=BY(c,5,seq.drink);
            if(di<0)return {};
            const auto& d=c->M->drinks[di];
            if(d.n_eff>1){
                const auto* ids=P32(c,d.eff_off);
                seq.effects.assign(ids,ids+d.n_eff);
            }
        }else if(kind==0&&index>=0&&index<zlen(c,Z_HAND)){
            const int slot=zget(c,Z_HAND,index);
            const auto& ref=c->g.cards[slot].number;
            if(ref.g||ref.n<=0)return {};
            const auto* resolved=refresh_card(c,slot);
            if(c->unsup||!resolved||resolved->n_play<2)return {};
            seq.card=ref.n;
            for(int i=0;i<resolved->n_play;++i)seq.effects.push_back(resolved->play[i].effect);
        }
        return seq;
    }

    static std::vector<int> statusEffects(const Position& p,const Json& status){
        std::vector<int> ids;
        for(const auto& effect:field(status,"effectIdList"))ids.push_back(p.lookup(effect));
        const auto* c=p.core.get();
        const auto* en=ench_row(c,p.sid(status,"statusEnchantId"));
        if(ids.empty()&&en&&en->n_eff>0){
            const auto* list=P32(c,en->eff_off);
            ids.assign(list,list+en->n_eff);
        }
        return ids;
    }

    // Return the position of a unique predecessor. Never cross a second
    // selector or conflate two occurrences of the same queued effect.
    static int predecessor(const Core* c,const std::vector<int>& chain,int queued){
        if(queued<0)return -1;
        int manual=-1,found=-1;
        for(size_t i=0;i<chain.size();++i){
            const auto* e=eff_ptr(c,chain[i]);
            if(!e){manual=-1;continue;}
            if(e->pick_range_type==1){manual=int(i);continue;}
            if(chain[i]==queued){
                if(found>=0||manual<0)return -1;
                found=manual;
            }
        }
        return found;
    }

    // Some in-hand actions trigger an equipment effect. Only accept an
    // unambiguous owner and never borrow followers from the played card.
    static SelectionSequence equipment(const Position& p,int selected,int queued,
                                       const string& owner={},int64_t instance=-1){
        SelectionSequence result;
        for(const auto& status:field(p.row,"statusList")){
            const auto id=str(status,"triggerItemId");
            const auto observed=num(status,"uid",-1);
            if(id.empty()||(!owner.empty()&&id!=owner)||(instance>0&&observed!=instance))continue;
            auto ids=statusEffects(p,status);
            if(selected>=0&&std::find(ids.begin(),ids.end(),selected)==ids.end())continue;
            if(queued>=0&&predecessor(p.core.get(),ids,queued)<0)continue;
            if(!result.item.empty())return {};
            result.effects=std::move(ids);result.item=id;result.uid=observed;
        }
        return result;
    }

    void annotate(const Position& p,Json& group) const {
        if(effects.size()<2)return;
        const auto source=num(group,"sourceCard",0);
        if((drink>=0&&source!=0)||(card>0&&source!=card))return;
        const int picked=p.sid(group,"effect");
        if(picked<0||std::count(effects.begin(),effects.end(),picked)!=1)return;
        for(const int queued:effects){
            const int at=predecessor(p.core.get(),effects,queued);
            if(at<0||effects[at]!=picked)continue;
            group["followingEffects"].push_back(p.db.label(queued));
        }
        if(!group.contains("followingEffects"))return;
        if(drink>=0)group["followingDrink"]=p.db.label(drink);
        if(card>0)group["followingCard"]=card;
        if(!item.empty()){
            group["followingItem"]=item;
            if(uid>0)group["followingUid"]=uid;
        }
    }
};

// Unity sorts the dialog separately. Only a live, verified list can supply
// positions. A negative reference is a simulation-local card, never a slot.
static string selections(const Position& p,const Core& c,const BindLog& log,Json* groups=nullptr) {
    string out;
    auto number=[](const CardNo& id){return id.g?-int(id.n):int(id.n);};
    for(int i=0;i<log.n_selects;++i){
        auto& e=log.selects[i];
        Json group;
        if(groups){
            // Keep the master bounds for diagnosis. Only existing candidates
            // can be selected, even when a fixed-size request exceeds the pool.
            const auto lo=std::min<int64_t>(e.pick_min,e.n_cand);
            const auto hi=std::min<int64_t>(e.pick_max?e.pick_max:e.pick_min,e.n_cand);
            group={{"effect",p.db.label(e.effect)},{"min",lo},{"max",hi},
                   {"sourceCard",number(e.source)},
                   {"requestedMin",e.pick_min},{"requestedMax",e.pick_max},
                   {"candidates",Json::array()},{"selected",Json::array()},{"names",Json::array()},
                   {"traits",Json::array()}};
            for(int k=0;k<e.n_cand;++k)group["candidates"].push_back(number(e.cand[k]));
        }
        out+=e.n_picked?"，随后选":"，随后不选";
        std::vector<std::pair<string,int>> labels;
        for(int j=0;j<e.n_picked;++j){
            auto n=e.picked[j];
            auto label=[&](const CardNo& ref)->string{
                const auto& row=field(field(p.row,"cards"),to_string(ref.n).c_str());
                for(int k=0;k<c.g.n_cards;++k){
                    const auto& card=c.g.cards[k];
                    if(card.number.n!=ref.n||card.number.g!=ref.g)continue;
                    const auto& id=p.db.label(card.produce_card_id);
                    if(!ref.g&&str(row,"id")==id&&!str(row,"name").empty())
                        return str(row,"name");
                    return str(p.db.names,(id+"/"+to_string(card.current_upgrade_count)).c_str());
                }
                return ref.g?string():str(row,"name");
            };
            auto name=label(n);
            if(groups){
                group["selected"].push_back(number(n));
                group["names"].push_back(name);
                group["traits"].push_back(selectionTrait(p,n));
            }
            if(!labels.empty()&&labels.back().first==name)++labels.back().second;
            else labels.emplace_back(name,1);
        }
        for(size_t j=0;j<labels.size();++j){
            const auto& [name,count]=labels[j];
            if(j)out+="、";
            out+=name.empty()?"（无法识别，请核对）":"「"+name+"」";
            if(count>1)out+=" ×"+to_string(count);
        }
        if(groups)groups->push_back(std::move(group));
    }
    return out;
}
#include "SelectionSearch.inl"
// A different first answer can itself play a card and open new prompts.
// A single greedy trace is not a proof of how many prompts a step has.
static bool needsSelectionSearch(const BindSelect& first){
    return first.n_cand>1||first.pick_min==0||first.pick_max!=1;
}
static Json choicesFor(Position& p,bool keep,std::vector<int>* manual=nullptr) {
    Json options=Json::array();
    auto c=std::make_unique<Core>();
    int32_t acts[32]{};
    int count=legal_actions(p.core.get(),acts);
    for(int i=0;i<count;++i){
        int k=acts[i]>>8,idx=acts[i]&255;
        if(keep&&k==1)continue;
        *c=*p.core;
        auto log=std::make_unique<BindLog>();
        c->blog=log.get();
        string line=action(p,*c,k,idx);
        if(k==1)line="第 "+to_string(p.bottles.at(idx))+" 瓶  "+line;
        const int status=session_step(c.get(),k,idx);
        if(manual&&log->n_selects&&(log->n_selects>1||needsSelectionSearch(log->selects[0])))
            manual->push_back(acts[i]);
        if(status)continue;
        line+=selections(p,*c,*log)+"  →  "+to_string(c->g.st.score)+" 分";
        if(!c->g.s_finished){
            line+=" · 第 "+to_string(c->g.s_turn)+" 回合";
            for(int j=0;j<c->g.zone_n[Z_HAND];++j)line+=" "+title(p,*c,j);
        }
        options.push_back(line);
    }
    return options;
}
using Route=std::vector<uint16_t>;
#include "CardIdentity.inl"
// A decision boundary includes automatic plays, skips and drinks. Hand indexes
// alone are not stable after a redraw, selection or a client-side sort.
struct Checkpoint {
    int64_t turn,played,score,hp,block,review,focus;
    uint32_t rng;
    int generated;
    int64_t stance, direct, stanceType, stage, buffs, timers;
    std::vector<std::array<int,4>> growth;
    std::vector<std::array<int,2>> supportUpgrades;
    std::vector<int64_t> pending,costs;
    using Id=std::array<int,4>;
    std::vector<Id> hand;
    struct Located { Id id; int zone; CardTraits traits; };
    std::array<int,7> zoneSizes{};
    std::vector<Located> instances;
    std::vector<int> drinks;
    std::vector<std::array<int,2>> picks;
    std::vector<int32_t> pickEffects;
    bool branchable=false;
    void addGroup(const BindSelect& e){
        branchable|=!pickEffects.empty()||needsSelectionSearch(e);
        pickEffects.push_back(e.effect);
        picks.push_back({-1,e.n_picked});
        for(int j=0;j<e.n_picked;++j)picks.push_back({e.picked[j].n,e.picked[j].g});
    }
    static Id identity(const Card& c){return {c.number.n,int(c.number.g),c.produce_card_id,c.current_upgrade_count};}
    explicit Checkpoint(const Core& c,bool live=true):turn(c.g.s_turn),played(c.g.st.play_count),score(c.g.st.score),
        hp(c.g.st.stamina),block(c.g.st.block),review(c.g.st.review),focus(c.g.st.lesson_buff),rng(c.g.rng),generated(int(c.g.d_generated_card_count)) {
        const auto& st=c.g.st;
        stance=st.stance_change_count;direct=st.direct_stance_change_count;
        stanceType=st.idol_status_type;stage=st.idol_status_step_count;buffs=st.enthusiastic_buff;
        timers=st.effect_timer_queue.n+st.end_turn_timer_queue.n;
        for(auto q:{&st.effect_timer_queue,&st.end_turn_timer_queue}){
            pending.push_back(q->n);
            for(int j=0;j<q->n;++j){
                pending.push_back(q->turn[j]);pending.push_back(q->nids[j]);
                pending.insert(pending.end(),q->ids[j],q->ids[j]+q->nids[j]);
            }
        }
        for(int j=0;j<st.n_play_card_cost_changes;++j){
            auto& v=st.play_card_cost_changes[j];
            if(v.remaining>0)costs.insert(costs.end(),{v.value,v.remaining,v.search_id});
        }
        for(int i=0;i<c.g.n_cards;++i){
            const auto& card=c.g.cards[i];
            if(!card.number.g&&(card.has_card_status_enchant||card.n_grows))
                growth.push_back({card.number.n,int(card.enchant_fired),card.current_upgrade_count,card.n_grows});
        }
        // Include support attribution, not only the final upgrade level.
        // Instance numbers can change when an identical copy is played.
        for(int j=0;j<c.g.d_n_turn_used_support_ids;++j)
            supportUpgrades.push_back({-1,c.g.d_turn_used_support_ids[j]});
        for(int j=0;j<c.g.zone_n[Z_HAND];++j){
            const auto& card=c.g.cards[c.g.zone[Z_HAND][j]];
            for(int k=0;k<card.n_support_upgrade_ids;++k)
                supportUpgrades.push_back({card.produce_card_id,card.support_upgrade_ids[k]});
        }
        std::sort(supportUpgrades.begin(),supportUpgrades.end());
        std::sort(growth.begin(),growth.end());
        for(int i=0;i<c.g.zone_n[Z_HAND];++i)hand.push_back(identity(c.g.cards[c.g.zone[Z_HAND][i]]));
        if(live||generated){
            instances.reserve(c.g.n_cards);
            for(size_t z=0;z<std::size(c.g.zone_n);++z){
                zoneSizes[z]=c.g.zone_n[z];
                for(int j=0;j<c.g.zone_n[z];++j){
                    const auto slot=c.g.zone[z][j];
                    auto id=identity(c.g.cards[slot]);
                    instances.push_back({id,int(z),live||id[1]?CardTraits::read(c,slot):CardTraits{}});
                }
            }
        }
        drinks.assign(c.g.drinks,c.g.drinks+c.g.n_drinks);
    }
    bool aligns(const Checkpoint& v) const {
        return turn==v.turn && played==v.played && drinks==v.drinks &&
            std::is_permutation(hand.begin(),hand.end(),v.hand.begin(),v.hand.end());
    }
    string changes(const Checkpoint& v) const {
        string out;
        auto add=[&](const char* reason){if(!out.empty())out+=",";out+=reason;};
        if(!std::is_permutation(hand.begin(),hand.end(),v.hand.begin(),v.hand.end()))add("hand");
        if(drinks!=v.drinks)add("drinks");
        if(hp!=v.hp)add("hp");
        if(score!=v.score)add("score");
        if(block!=v.block||review!=v.review||focus!=v.focus)add("buff");
        if(rng!=v.rng)add("rng");
        if(supportUpgrades!=v.supportUpgrades)add("support");
        if(stance!=v.stance||stanceType!=v.stanceType||stage!=v.stage)add("stance");
        if(growth!=v.growth)add("growth");
        if(buffs!=v.buffs)add("enthusiasm");
        if(timers!=v.timers||pending!=v.pending)add("timers");
        if(costs!=v.costs)add("cost");
        return out;
    }
};
struct Plan {
    // Present only on an immutable copy handed to the selection UI.
    std::weak_ptr<const Data> publishedData;
    uint64_t publishedRevision=0;
    RouteValue quality;
    int64_t forecast=-1;
    int firstCard=-1;
    int64_t hp=0,drinks=0,reward=0;
    string advice;
    Route path;
    std::vector<Checkpoint> before;
    int64_t game=-1,seed=-1,session=-1,section=-1;
    std::vector<int> original;
    string mode;
    // Generated numbers refer to simulation-local cards. Original numbers
    // refer to observed game instances. The two namespaces can overlap.
    std::vector<int> equivalentFirst;
    std::shared_ptr<const ModalOpening> opening;
    int substituted=0,rebound=0,selectionSwaps=0;
    bool align(size_t index,const Checkpoint& live,int actual=-1,const ModalAnswers* confirmed=nullptr,
               const Json* observedRow=nullptr){
        const auto& step=before.at(index);
        if(step.turn!=live.turn||step.played!=live.played||step.drinks!=live.drinks)return false;
        int alternate=0;
        const auto hasHand=[](const auto& hand,int number){
            return std::any_of(hand.begin(),hand.end(),[&](const auto& id){return !id[1]&&id[0]==number;});
        };
        if(index==1&&firstCard>0&&live.played>before.front().played){
            if(actual>0&&actual!=firstCard)alternate=actual;
            if(actual<=0&&hasHand(live.hand,firstCard)&&!hasHand(step.hand,firstCard)){
                // No reliable manual-play log: the remaining hand must
                // identify exactly one missing interchangeable copy.
                for(int n:equivalentFirst)if(hasHand(step.hand,n)&&!hasHand(live.hand,n)){
                    if(alternate)return false;
                    alternate=n;
                }
            }
            if(alternate&&std::find(equivalentFirst.begin(),equivalentFirst.end(),alternate)==equivalentFirst.end())
                return false;
        }
        std::map<int,int> swaps;
        if(confirmed){
            // Only the just-completed action can own these prompts. A
            // concurrent different first play has a separate identity path.
            if(index!=1||alternate||!opening||step.zoneSizes!=live.zoneSizes||
               !opening->match(*confirmed,swaps))return false;
            if(observedRow)for(const auto& [id,replacement]:swaps){
                const auto& card=field(field(*observedRow,"cards"),to_string(replacement).c_str());
                if(!card.is_object()||!field(card,"solverErrors").empty()||num(card,"fusion",1)>1||
                   !field(card,"fusionChildren").empty())return false;
            }
        }
        if(!step.generated&&!alternate&&swaps.empty())return step.aligns(live);
        const auto swapNumber=[&](int n){
            if(alternate&&n==firstCard)return alternate;
            if(alternate&&n==alternate)return firstCard;
            if(auto it=swaps.find(n);it!=swaps.end())return it->second;
            return n;
        };
        const int count=step.generated;
        if(count<0||count>GKMS_MAX_CARDS)return false;
        std::array<int,GKMS_MAX_CARDS+1> bound{};
        int matched=0;
        // Compare complete affected piles in order, including all original
        // cards as anchors. Equal new copies are paired by their occurrence
        // in the resulting pile, never by sorting observed instance numbers.
        // No lookup can move a copy to a different pile or reuse an old ID.
        for(size_t zone=0;zone<step.zoneSizes.size();++zone){
            bool changed=false;
            for(const auto& x:step.instances)if(x.zone==int(zone)&&x.id[1]){changed=true;break;}
            if(!changed)continue;
            if(step.zoneSizes[zone]!=live.zoneSizes[zone])return false;
            size_t pos=0;
            for(const auto& from:step.instances){
                if(from.zone!=int(zone))continue;
                while(pos<live.instances.size()&&live.instances[pos].zone!=int(zone))++pos;
                if(pos>=live.instances.size())return false;
                const auto& to=live.instances[pos++];
                if(to.id[1]||to.id[0]<=0||from.id[2]!=to.id[2]||from.id[3]!=to.id[3])return false;
                if(!from.id[1]){
                    if(swapNumber(from.id[0])!=to.id[0])return false;
                    continue;
                }
                const int local=from.id[0];
                if(local<=0||local>count||bound[local]||from.id[1]!=1||
                   std::find(original.begin(),original.end(),to.id[0])!=original.end()||
                   !(from.traits==to.traits))return false;
                if(std::find(bound.begin()+1,bound.begin()+count+1,to.id[0])!=bound.begin()+count+1)return false;
                bound[local]=to.id[0];++matched;
            }
        }
        if(alternate||!swaps.empty()){
            // The observed remaining copy and the played copy must also
            // land in the predicted zones after exchanging the two IDs.
            const auto matches=[&](int number){
                auto locate=[](const auto& cp,int n){
                    for(const auto& entry:cp.instances)
                        if(!entry.id[1]&&entry.id[0]==n)return &entry;
                    return static_cast<const Checkpoint::Located*>(nullptr);
                };
                auto a=locate(step,number),b=locate(live,swapNumber(number));
                return a&&b&&a->zone==b->zone&&a->id[2]==b->id[2]&&a->id[3]==b->id[3]&&
                       a->traits==b->traits&&(!confirmed||!a->traits.anchored);
            };
            if(alternate&&(!matches(firstCard)||!matches(alternate)))return false;
            for(const auto& pair:swaps)if(!matches(pair.first))return false;
        }
        auto translate=[&](auto& id){
            if(!id[1]){id[0]=swapNumber(id[0]);return true;}
            if(id[1]!=1||id[0]<=0)return false;
            if(id[0]>count){id[0]-=count;return true;}
            if(!bound[id[0]])return false;
            id[0]=bound[id[0]];id[1]=0;
            return true;
        };
        auto hand=step.hand;
        for(auto& id:hand)if(!translate(id))return false;
        if(!std::is_permutation(hand.begin(),hand.end(),live.hand.begin(),live.hand.end()))return false;
        // Validate all references before changing even the private plan copy.
        auto known=[&](const auto& ref){auto copy=ref;return translate(copy);};
        for(size_t i=index;i<before.size();++i){
            for(const auto& id:before[i].hand)if(!known(id))return false;
            for(const auto& id:before[i].picks)if(id[0]>=0&&!known(id))return false;
        }
        for(size_t i=index;i<before.size();++i){
            for(auto& id:before[i].hand)translate(id);
            for(auto& id:before[i].picks)if(id[0]>=0)translate(id);
            if(!swaps.empty()){
                auto& growth=before[i].growth;
                for(auto& entry:growth)entry[0]=swapNumber(entry[0]);
                std::sort(growth.begin(),growth.end());
            }
        }
        substituted=alternate;rebound=matched;selectionSwaps=int(swaps.size()/2);
        return true;
    }
    bool sameExam(const Json& r)const {
        return game>=0&&seed>=0&&game==num(r,"game",-1)&&seed==num(r,"seed",-1)&&
               session==num(r,"session",-1)&&mode==str(r,"mode")&&
               (mode!="Competition"||(section>=0&&section==num(r,"competitionSectionIndex",-1)));
    }
};
// Only a prefix with identical actions and prompt answers has already been
// explored. Revisit a changed opening at that step, or the following step
// when just the answers changed. The overall time budget is never reset.
static size_t resumePickSearch(const Plan& old,const Plan& next,size_t cursor){
    const size_t n=std::min({cursor,old.path.size(),next.path.size(),old.before.size(),next.before.size()});
    for(size_t i=0;i<n;++i){
        if(old.path[i]!=next.path[i])return std::max(size_t(1),i);
        if(old.before[i].picks!=next.before[i].picks||old.before[i].pickEffects!=next.before[i].pickEffects)
            return i+1;
    }
    return std::max(size_t(1),n);
}
static Route expand(const Route& path) {
    Route steps;
    for(auto a:path){
        // MainWheel may combine a drink and a card in one search action.
        if((a>>8)==3){steps.push_back((a>>4)&15);steps.push_back((2<<8)|(a&15));}
        else steps.push_back(a);
    }
    return steps;
}
struct ReplayFailure {
    int step=0,expected=-1,actual=-1;
    Json context;
    string explanation(const string& why,const string& drift={},bool supportGap=false) const {
        if(why!="policy"&&why!="selection"&&why!="drinks"){
            const bool random=drift.find("rng")!=string::npos;
            if(supportGap&&(random||drift.find("support")!=string::npos))return "支援卡未读全，牌序可能偏离";
            if(drift.find("support")!=string::npos)return random?"支援强化和随机状态变化":"支援强化与预计不同";
            if(random&&why=="card"&&step>0)return "随机状态变化，原路线第 "+to_string(step)+" 步缺牌";
            if(random&&why=="unaligned")return drift.find("hand")!=string::npos?
                "手牌和随机状态变化":"随机状态变化，后续牌序需重算";
        }
        if(why=="illegal"){
            if(context.is_object())return "第 "+to_string(num(context,"turn"))+" 回合「"+str(context,"card")+"」无法使用";
            return "原路线后续操作无法执行";
        }
        if(why=="card")return "原路线需要的牌不在手中";
        if(why=="selection")return "可选卡牌发生变化";
        if(why=="drinks")return "可用饮料发生变化";
        if(why=="turn")return "回合或出牌次数发生变化";
        if(why=="policy")return "当前策略或剩余回合已变化";
        if(why=="unaligned")return "手牌或回合进度与原路线不符";
        return "原路线未能通过复算";
    }
};
// A search action only encodes the first explicit pick. The same action can
// open several prompts, each with multiple targets. Keep the cursor local to
// this replay and resolve all targets against each prompt's legal candidates.
struct ReplayLog : BindLog {
    const Checkpoint* expected=nullptr;
    size_t cursor=0;
    int missing=-1;
    static int select(void* raw,int32_t effect,int64_t minimum,int64_t maximum,
                      const int32_t* candidates,int32_t count,int64_t* picked){
        auto& c=*static_cast<Core*>(raw);
        auto& log=*static_cast<ReplayLog*>(c.blog);
        const auto& step=*log.expected;
        const auto& picks=step.picks;
        const auto pos=log.cursor;
        // Prompts with no requested count are not logged by the greedy selector.
        if(!minimum&&!maximum)return -1;
        if(pos>=picks.size()||picks[pos][0]!=-1||size_t(log.n_selects)>=step.pickEffects.size()||
           step.pickEffects[log.n_selects]!=effect)return 0;
        const int n=picks[pos][1];
        if(n<0||n>count||n>GKMS_MAX_SMALL||n<std::min<int64_t>(minimum,count)||
           (maximum>0&&n>maximum)||size_t(n)>=picks.size()-pos)return 0;
        for(int j=0;j<n;++j){
            const auto& id=picks[pos+1+j];
            int k=0;
            for(;k<count;++k){
                const auto number=c.g.cards[candidates[k]].number;
                if(number.n==id[0]&&number.g==id[1])break;
            }
            if(k==count||std::find(picked,picked+j,k)!=picked+j){
                log.missing=id[0];
                return 0;
            }
            picked[j]=k;
        }
        log.cursor=pos+1+n;
        return n;
    }
};
static Json replay(const Position& p,const Route& path,bool keep,Plan* record=nullptr,
                   const Plan* previous=nullptr,size_t offset=0,string* reason=nullptr,ReplayFailure* failure=nullptr,
                   bool repair=false,int64_t direct=-1,RouteValue* replayQuality=nullptr,
                   const Plan* prefix=nullptr,Core* afterPrefix=nullptr) {
    const auto start=offset;
    auto reject=[&](const char* why,int wanted=-1,int found=-1){
        if(reason)*reason=why;
        if(failure){failure->step=int(offset-start);failure->expected=wanted;failure->actual=found;}
        return Json();
    };
    auto c=std::make_unique<Core>(*p.core);
    if(direct>=0)c->g.st.direct_stance_change_count=direct;
    Json lines=Json::array(),groups=Json::array(),answers=Json::array();string next,actionText;
    auto log=std::make_unique<ReplayLog>();
    c->blog=log.get();
    auto bottles=p.bottles;
    int64_t immediate=0,remaining=0; int firstSlot=-1,firstKind=-1;
    if(record){
        record->game=num(p.row,"game",-1);record->seed=num(p.row,"seed",-1);
        record->session=num(p.row,"session",-1);
        record->mode=str(p.row,"mode");
        record->section=num(p.row,"competitionSectionIndex",-1);
        for(const auto& item:p.slots)record->original.push_back(item.first);
    }
    for(auto a:expand(path)){
        int code=a>>8, idx=a&255;
        int selection=-1;
        if(code>=8){
            selection=code-8;
            code=(idx&128)?2:0;
            idx&=15;
        }
        int kind=code==0?1:code==1?2:0;
        if(code>2||c->g.s_finished||(kind==1&&keep))return reject("policy");
        Checkpoint now(*c,record&&record->before.size()==1&&(record->opening||!record->equivalentFirst.empty()));
        const auto* expected=previous?&previous->before.at(offset++):
            prefix&&offset<prefix->before.size()?&prefix->before[offset++]:nullptr;
        if(expected){
            if(!repair&&(expected->turn!=now.turn||expected->played!=now.played))return reject("turn");
            if(kind==0){
                if(size_t(idx)>=expected->hand.size())return reject("card");
                const auto& card=expected->hand[idx];
                auto it=std::find(now.hand.begin(),now.hand.end(),card);
                if(it==now.hand.end())return reject("card",card[0],size_t(idx)<now.hand.size()?now.hand[idx][0]:-1);
                idx=int(it-now.hand.begin());
            }else if(kind==1&&now.drinks!=expected->drinks)return reject("drinks");
        }
        int32_t legal[32]{};
        int count=legal_actions(c.get(),legal);
        if(std::find(legal,legal+count,(kind<<8)|idx)==legal+count){
            if(failure&&expected&&kind==0&&size_t(idx)<now.hand.size()){
                auto& st=c->g.st;
                failure->context={{"turn",now.turn},{"card",title(p,*c,idx)},{"instance",now.hand[idx][0]},
                    {"expectedHp",expected->hp},{"hp",now.hp},{"expectedBlock",expected->block},{"block",now.block},
                    {"expectedCosts",expected->costs},{"costs",now.costs},{"playable",st.playable},
                    {"stance",now.stanceType},{"stage",now.stage},{"fullPower",st.full_power_point}};
            }
            return reject("illegal");
        }
        auto text=action(p,*c,kind,idx);
        if(kind==1){
            if(size_t(idx)>=bottles.size())return reject("drinks");
            text="第 "+to_string(bottles[idx])+" 瓶  "+text;
            bottles.erase(bottles.begin()+idx);
        }
        if(expected&&!expected->picks.empty()){
            if(c->g.st.select_index_queue.n)return reject("selection");
            log->expected=expected;
            log->cursor=0;
            c->select_cb=&ReplayLog::select;
        }else if(selection>=0){
            auto& q=c->g.st.select_index_queue;
            if(q.n)return reject("selection");
            q.n=1;q.len[0]=1;q.v[0][0]=selection;
        }
        // The action removes a drink or may change the played card's level.
        // Snapshot the resolved order before that happens.
        const auto sequence=next.empty()?SelectionSequence::action(c.get(),kind,idx):SelectionSequence{};
        log->n_events=log->n_selects=log->overflow=0;
        if(session_step(c.get(),kind,idx)!=0||log->overflow||c->g.st.select_index_queue.n)return reject("step");
        if(c->select_cb){
            c->select_cb=nullptr;
            if(log->cursor!=expected->picks.size())return reject("selection",log->missing);
        }
        for(int i=0;i<log->n_selects;++i){
            const auto& e=log->selects[i];
            if(i==0&&selection>=0&&expected&&e.n_picked==1){
                for(int k=0;k<e.n_cand;++k)
                    if(e.cand[k].n==e.picked[0].n&&e.cand[k].g==e.picked[0].g){selection=k;break;}
                if(selection>240)return reject("selection");
            }
            now.addGroup(e);
            // A bare action stream loses optional skips and later multi-picks.
            // Preserve the ordered candidates and explicit empty groups, too.
            Json selected=Json::array(),indices=Json::array();
            for(int k=0;k<e.n_picked;++k){
                const auto& id=e.picked[k];
                int index=0;
                while(index<e.n_cand&&(e.cand[index].n!=id.n||e.cand[index].g!=id.g))++index;
                if(index==e.n_cand)return reject("selection",id.n);
                indices.push_back(index);
                selected.push_back({id.n,id.g});
            }
            answers.push_back({{"step",lines.size()},{"effect",p.db.label(e.effect)},
                {"count",e.n_cand},{"indices",std::move(indices)},{"instances",std::move(selected)}});
        }
        // select() already matched distinct instances in each prompt. The
        // engine sorts the returned indices by the current candidate order.
        // Replaying to the end measures any consequence of that new order.
        if(expected&&(expected->picks.size()!=now.picks.size()||expected->pickEffects!=now.pickEffects))
            return reject("selection",expected->picks.size()>1?expected->picks[1][0]:-1,now.picks.size()>1?now.picks[1][0]:-1);
        if(next.empty())actionText=text;
        text+=selections(p,*c,*log,next.empty()?&groups:nullptr);
        if(next.empty()){
            for(auto& group:groups){
                sequence.annotate(p,group);
                if(!group.contains("followingEffects"))
                    SelectionSequence::equipment(p,p.sid(group,"effect"),-1).annotate(p,group);
            }
            next=text;firstKind=kind;firstSlot=idx;
            if(record){
                record->advice=next;
                if(kind==0){
                    record->firstCard=now.hand.at(idx)[0];
                    record->equivalentFirst=interchangeableHand(p,idx,legal,count);
                }
                if(!groups.empty())record->opening=ModalOpening::capture(p,groups,kind,record->firstCard,idx);
            }
            immediate=c->g.st.score-p.core->g.st.score;remaining=c->g.st.stamina;
        }
        lines.push_back("第 "+to_string(now.turn)+" 回合    "+text+"   "+to_string(c->g.st.score)+" 分");
        if(record){
            record->before.push_back(std::move(now));
            record->path.push_back(selection>=0?((8+selection)<<8)|(kind==0?128:0)|idx:(code<<8)|idx);
        }
    }
    if(afterPrefix){
        *afterPrefix=*c;
        afterPrefix->blog=nullptr;
        afterPrefix->select_cb=nullptr;
        return true;
    }
    if(!c->g.s_finished||next.empty()||(prefix&&offset!=prefix->before.size()))return reject("incomplete");
    if(record)record->quality=p.tops.value(*c);
    if(replayQuality)*replayQuality=p.tops.value(*c);
    Json result=Json{{"score",c->g.st.score},{"hp",c->g.st.stamina},{"drinks",c->g.n_drinks},{"next",next},{"nextSlot",firstSlot},{"nextKind",firstKind},{"gain",immediate},{"afterHp",remaining},{"route",std::move(lines)}};
    result["routePicks"]=std::move(answers);
    result["scoreSplit"]=SolveConditions::breakdown(c->g.st);
    result["conditionGap"]=p.tops.limits.gap(c->g.st);
    result["conditionsMet"]=num(result,"conditionGap")==0;
    if(!groups.empty()){
        result["actionText"]=std::move(actionText);
        result["selectionGroups"]=std::move(groups);
    }
    if(p.tops.mode.active()||p.tops.mode.ordinaryLesson)result["tops"]=p.tops.describe(p.db,*p.core,*c);
    if(auto progress=p.tops.preview(p.db,*p.core,*c);!progress.is_null())result["mission"]=std::move(progress);
    return result;
}
// Keep the nominal leaders and a separately verified route per opening.
// Workers never share their replay state or update the published plan.
struct BatchResult {
    const TopsObjective* tops=nullptr;
    using Verify=std::function<bool(const Route&,int64_t)>;
    Verify verify;
    int64_t target=0;
    int64_t openingTurn=0;
    int rotation=0;
    std::map<int,int> probes;
    std::map<int,uint32_t> continuations;
    struct Path : RouteValue { Route path; };
    struct Bucket {
        std::array<Path,3> best{};
        Path stable;
        std::array<Route,4> recent{};
        size_t cursor=0;
        int64_t visits=0,lastGain=0;
        void checkGoal(RouteValue value,const uint16_t* actions,size_t length,const Verify& verify){
            // Check before nominal pruning, even when this route never enters
            // the top three. Bound memory and stop at the first proven hit.
            if(!stable.path.empty())return;
            for(const auto& path:recent)if(path.size()==length&&
                std::equal(path.begin(),path.end(),actions))return;
            auto& path=recent[cursor++%recent.size()];
            path.assign(actions,actions+length);
            if(!verify(path,value.score))return;
            static_cast<RouteValue&>(stable)=value;
            stable.path=std::move(path);
        }
        void offer(RouteValue value,const uint16_t* actions,size_t length){
            if(!value.beats(best.back()))return;
            for(const auto& p:best)if(p.score==value.score&&p.path.size()==length&&
                std::equal(p.path.begin(),p.path.end(),actions))return;
            size_t pos=best.size()-1;
            while(pos&&value.beats(best[pos-1])){best[pos]=std::move(best[pos-1]);--pos;}
            static_cast<RouteValue&>(best[pos])=value;
            best[pos].path.assign(actions,actions+length);
        }
        void merge(Bucket& other){
            for(auto& pick:other.best)if(pick.score>=0)
                offer(pick,pick.path.data(),pick.path.size());
            if(!other.stable.path.empty()&&other.stable.beats(stable))stable=std::move(other.stable);
        }
        bool hasAlternative()const{
            return !stable.path.empty()&&std::none_of(best.begin(),best.end(),
                [&](const auto& pick){return pick.path==stable.path;});
        }
    };
    std::map<int,Bucket> moves;
    SearchResult result{};
    int64_t total=0,highest=-1;
    static int key(int a){return (a>>8)==3?(a>>4)&15:a;}
    static void observe(void* raw,Completion* r,const Core* end){
        if(!r->n)return;
        auto& self=*static_cast<BatchResult*>(raw);
        auto& item=self.moves[key(r->path[0])];
        ++self.total;++item.visits;
        RouteValue value{0,r->score,0};
        if(self.tops){
            value=self.tops->value(*end);
            r->major=value.major;
            r->minor=value.minor;
        }
        if(value.beats(item.best[0]))item.lastGain=self.total;
        if(self.verify&&value.score>=self.target)
            item.checkGoal(value,r->path,size_t(r->n),self.verify);
        item.offer(value,r->path,size_t(r->n));
        self.highest=std::max(self.highest,r->score);
    }
    static int opening(void* raw,const Completion* route,const Core* c,const uint16_t* legal,int count,int chosen){
        auto& self=*static_cast<BatchResult*>(raw);
        if(route->n){
            // Explore each legal same-turn follow-up to a cantrip, including the
            // newly drawn card. Never force a particular card or illegal move.
            const int first=route->path[0];
            const bool selectedPlay=(first>>8)>=8&&(first&128);
            if(!self.tops||c->g.st.turn!=self.openingTurn||((first>>8)!=2&&!selectedPlay))return chosen;
            auto& seen=self.continuations[route->path[0]];
            for(int j=0;j<count;++j){
                const int i=(self.rotation+j)%count;
                const bool pick=(legal[i]>>8)==4&&(legal[i]&128);
                if(!pick&&((legal[i]>>8)!=2||(legal[i]&255)>=8))continue;
                const auto bit=uint32_t(1)<<(pick?8+i:(legal[i]&255));
                if(!(seen&bit)){seen|=bit;return i;}
            }
            return chosen;
        }
        const int attempts=self.tops?8:2;
        // Try each opening before repeating it. A failed simulation can
        // terminate a batch, so rotate the first probe on the next attempt.
        // The initial greedy rollout is not a probe. Include each selectable
        // rank in the first sweep, keeping the unmodified sweep for plain hands.
        const bool selections=count>0&&(legal[count-1]>>8)==4;
        if(self.total<count*attempts+(selections?1:0)){
            int64_t least=attempts;
            int next=chosen;
            for(int j=0;j<count;++j){
                const int i=(self.rotation+j)%count;
                if((legal[i]>>8)>2&&(legal[i]>>8)!=4)continue;
                const auto visits=self.probes[legal[i]];
                if(visits<least){least=visits;next=i;}
            }
            if(least<attempts){
                // Count attempts separately from completed routes so a broken
                // effect cannot repeatedly starve every other legal move.
                ++self.probes[legal[next]];
                return next;
            }
        }
        if(self.total%16!=0)return chosen;
        double best=-1;
        int next=chosen;
        for(int i=0;i<count;++i){
            if((legal[i]>>8)>2)continue;
            const auto it=self.moves.find(legal[i]);
            if(it==self.moves.end()||!it->second.visits)continue;
            const auto& b=it->second;
            const double quality=double(b.best[0].score+1)/(self.highest+1.);
            const double priority=quality+.30*std::sqrt(std::log(2.+self.total)/b.visits)
                +(self.total-b.lastGain<128?.08:0.);
            if(priority>best){best=priority;next=i;}
        }
        return next;
    }
};
#include "HybridSearch.inl"
#include "SelectorEngine.inl"
// Never import an earlier score. Only an entire legal suffix replayed against the
// new observation is a candidate, including when a search was cancelled mid-turn.
void Solve(const Json& row,int seconds,bool keep,int64_t target,std::function<bool()> current,
           std::function<void(Json)> send,std::shared_ptr<const Plan>* issued=nullptr) {
    if(issued)issued->reset();
    SOLVER_GROUP("engine");
    SOLVER_STAGE("restore","position");
    if(flag(row,"tutorialRestricted")){
        if(current())send(Json{{"state","tutorial"},{"note","请按游戏教程操作"},{"targetMet",false}});
        return;
    }
    if(str(row,"mode")=="Contest"||str(row,"mode")=="Angya"||str(row,"mode")=="TourAuto"||
       str(row,"mode")=="Unknown"||flag(row,"replay")||flag(row,"forecast"))
        throw Error("当前不是手动出牌局面");
    Position p(row);
    if(!current())return;
    static thread_local Plan last;
    static std::atomic<uint64_t> serial{0};
    const auto searchId=++serial;
    static thread_local std::vector<Plan> reserves;
    static thread_local uint64_t lastRevision=0;
    const bool conditionsChanged=lastRevision!=p.conditions.revision;
    if(conditionsChanged){last=Plan{};reserves.clear();lastRevision=p.conditions.revision;}
    static thread_local std::weak_ptr<const Data> lastRelease;
    if(lastRelease.lock()!=p.release){last=Plan{};reserves.clear();lastRelease=p.release;}
    // The latest background winner might have changed after a dialog opened.
    // Prefer the exact plan confirmed by the user, never its old forecast.
    // The normal alignment and full suffix replay below are still mandatory.
    bool selectionLocked=false;
#ifdef GKMS_CONFIRMED_PLAN
    if(auto saved=GKMS_CONFIRMED_PLAN(row);
       saved&&saved->publishedData.lock()==p.release&&saved->publishedRevision==p.conditions.revision&&
       saved->sameExam(row)&&saved->before.size()>1&&saved->before.size()==saved->path.size()){
        last=*saved;
        reserves.clear();
        selectionLocked=true;
    }
#endif
    Json best;
    int64_t bestScore=-1;
    const auto visible=LastShown();
    if(p.competition.active&&!last.sameExam(row)){last=Plan{};reserves.clear();}
    const bool sameDisplay=!conditionsChanged&&visible.game>=0&&visible.game==num(row,"game",-1)&&visible.seed==num(row,"seed",-1)&&
        (!p.competition.active||last.sameExam(row));
    const int64_t previousScore=sameDisplay?visible.score:last.sameExam(row)?last.forecast:-1;
    bool replanning=false;
    const auto equipmentNote=p.confidenceIssue();
    const bool captureGap=!equipmentNote.empty();
    Json observedRng;
    const auto& profile=p.db.profile(row);
    const bool restricted=p.tops.limits.constrained();
    // The offline comparator also replays archived packs with the previous API.
#ifdef GKMS_COMPARE_OLD_OBJECTIVES
    const int goal=p.conditions.revision?0:goalMode.load();
    keep=!p.conditions.revision&&(keep||goal==2);
#else
    constexpr int goal=0;
    keep=false;
#endif
    const int manual=goal==1?manualTarget.load():0;
    // Both lesson types compare remaining stamina when scores tie. Only
    // Refine uses the TOPS master, mission rewards and inter-section carry.
    const bool tops=p.tops.mode.active()||p.tops.mode.ordinaryLesson;
    const bool taskSearch=p.tops.prioritize();
    const bool compareOpenings=tops||taskSearch||restricted;
    if(tops||(p.tops.mode.tour&&p.tops.mode.target()>0)||(p.tops.mode.ranked()&&(p.tops.mode.target()>0||p.tops.mode.guaranteed())))
        target=p.tops.mode.target();
    if(manual>0)target=manual;
    if(goal!=1)target=0;
    p.tops.configure(goal,target,manual>0);
    RouteValue incumbent,nearQuality;
    Json nearest;
    Plan nearPlan;
    int misses=0;
    const bool qualified=goal==1&&!manual&&p.tops.mode.guaranteed();
    bool compared=false;
    const int budget=std::clamp(seconds,1,60);
    const bool targetAboveLimit=p.rd.has_score_cap&&target>p.rd.score_cap;
    const bool extend=continuous.load()&&!restricted&&!targetAboveLimit&&!captureGap&&
                      !(goal==1&&target<=0&&!qualified);
    std::map<int,Plan> plans;
    std::map<int,int64_t> samples;
    int verified=0,rejected=0,recovered=0,enumerated=0,cacheHits=0;
    double firstValid=-1;
    const bool uncertain=p.directLow!=p.directHigh;
    string stopReason;
    const auto logged=num(row,"lastLoggedCardInstance",-1);
    const auto played=num(row,"examCardPlayCount",-1);
    const auto observedPlay=logged>0 ? logged :
        (played>0 && num(row,"lastPlayedAtCount",-1)==played ? num(row,"lastPlayedInstance",-1) : -1);
    // A matching simulation can align a route, but cannot establish a
    // player's deviation. An unbound legacy move can belong to an older play.
    const auto actual=observedPlay>0 ? observedPlay :
        (flag(row,"lastPlayedKnown") ? -1 : p.confirmedCard);
    auto playedSince=[&](const Plan& prior)->int{
        if(prior.before.empty()||actual<=0||actual>INT32_MAX)return -1;
        const auto& start=prior.before.front();
        const auto delta=played-start.played;
        if(delta!=1 && !(delta>1 && logged>0))return -1;
        if(std::none_of(start.hand.begin(),start.hand.end(),[&](const auto& id){
            return !id[1] && id[0]==actual;
        }))return -1;
        return int(actual);
    };
    const bool different=sameDisplay&&observedPlay>0&&visible.card>0&&observedPlay!=visible.card&&
        visible.played>=0&&played==visible.played+1;
    string deviation;
    if(different){
        auto card=str(field(field(row,"cards"),to_string(actual).c_str()),"name");
        deviation="原建议 "+visible.action+" · 实际出牌 "+(card.empty()?to_string(actual):card);
    }
    static thread_local uint64_t series=0;
    const uint64_t batch=series++;
    int64_t initial=-1;
    const double started=nowSec();
    double improvedAt=started;
    int workers=1;
    int64_t rollouts=0;
    string resume="new",changes;
    int advanced=0;
    bool incomplete=false;
    ReplayFailure failure;
    int rebound=0,substituted=0,selectionSwaps=0;
    string replanReason;
    Json costChange;
    int attempts=0,unsupported=0,firstLine=0,firstInfo=0;
    int selectionTrials=0,selectionLimited=0,selectionVerified=0;
    HybridStats hybrid;
    bool exhausted=false;
    auto detail=[&](){
        Json diagnostic{{"searchId",searchId},{"verified",verified},{"rejected",rejected},{"recovered",recovered},
            {"firstValidMs",int(firstValid*1000)},{"enumerated",enumerated},{"cacheHits",cacheHits},
            {"pack",p.db.revision},{"master",p.db.master},{"attempts",attempts},
            {"direct",p.core->g.st.direct_stance_change_count},{"directMin",p.directLow},{"directMax",p.directHigh},
            {"directSource",p.directSource},{"confirmedCard",p.confirmedCard},{"workers",workers},{"rollouts",rollouts},{"unsupported",unsupported},{"line",firstLine},{"info",firstInfo},{"replayStep",failure.step},
            {"expected",failure.expected},{"actual",failure.actual},{"ms",int((nowSec()-started)*1000)}};
        diagnostic["equipment"]={{"supports",field(row,"supportCardList").size()},{"active",p.rd.n_supports},
            {"used",p.core->g.d_n_turn_used_support_ids},{"items",field(row,"itemList").size()},
            {"supportGap",p.supportGap},{"itemGap",p.itemGap}};
        for(auto [id,n]:p.observedFires)diagnostic["rawFireCounts"][p.db.label(id)]=n;
        hybrid.describe(diagnostic);
        diagnostic["conditions"]=p.tops.limits.describe();
        if(selectionLocked)diagnostic["selectionLocked"]=true;
        diagnostic["conditionMisses"]=misses;
        diagnostic["openingBound"]=p.openingBound;
        diagnostic["supportRecovered"]=p.supportRecovered;
        if(captureGap)diagnostic["captureWarning"]=equipmentNote;
        if(!observedRng.is_null())diagnostic["rngChange"]=observedRng;
        if(rebound)diagnostic["boundGeneratedCards"]=rebound;
        if(selectionTrials||selectionLimited){
            diagnostic["selectionTrials"]=selectionTrials;
            diagnostic["selectionLimited"]=selectionLimited;
            diagnostic["selectionVerified"]=selectionVerified;
        }
        if(substituted)diagnostic["equivalentPlayedInstance"]=substituted;
        if(selectionSwaps)diagnostic["equivalentSelectionPairs"]=selectionSwaps;
        if(!replanReason.empty())diagnostic["replanReason"]=replanReason;
        if(!failure.context.is_null())diagnostic["failedAction"]=failure.context;
        if(!costChange.is_null())diagnostic["costChange"]=costChange;
        return diagnostic;
    };
    SOLVER_STAGE("evaluate","choices");
    std::vector<int> manualActions;
    auto branches=choicesFor(p,keep,&manualActions);
    auto publish=[&](){
        // Only visible, validated results count towards the displayed gain.
        if(initial<0)initial=bestScore;
        best["improvement"]=std::max<int64_t>(0,bestScore-initial);
        best["seconds"]=nowSec()-started;
        best["secondsWhole"]=int(nowSec()-started);
        best["effectiveTarget"]=target;
        best["targetSource"]=manual>0?"manual":target>0?"automatic":"none";
        if(manual==0&&target>0&&p.tops.mode.estimated)best["targetSource"]="range";
        if(p.tops.mode.ranked()){
            best["qualifyingRank"]=p.tops.mode.clearRank;
            best["qualifyingScore"]=p.tops.mode.rankTarget();
            best["guaranteedRank"]=p.tops.mode.guaranteed();
            best["estimatedRank"]=p.tops.mode.estimated;
            best["forecastRank"]=p.tops.mode.placement(bestScore);
        }
        if(p.tops.mode.tour)best["tourGrade"]=p.tops.mode.tourGrade(bestScore);
        best["stopReason"]=stopReason;
        best["rankUncertain"]=uncertain&&(!best.value("sameRoute",false)||num(best,"scoreLow")!=num(best,"scoreHigh"));
        if(captureGap){
            best["captureWarning"]=equipmentNote;
            best["targetVerified"]=false;
            best["rankUncertain"]=true;
            if(best.contains("mission"))best["missionVerified"]=false;
        }
        best["targetMissing"]=goal==1&&target<=0&&!qualified;
        if(targetAboveLimit)best["targetAboveLimit"]=true;
        best["scoreMet"]=goal==1&&(qualified||(target>0&&bestScore>=target))&&best.value("targetVerified",true);
        best["targetMet"]=flag(best,"scoreMet")&&!p.tops.needsFullResult(best);
        best["idle"]=int(nowSec()-improvedAt);
        best["detail"]=detail();
        best["detail"]["routePicks"]=best.at("routePicks");
        best["detail"]["routeActions"]=last.path;
        best["detail"]["scoreSplit"]=best.at("scoreSplit");
        best["requirements"]=p.tops.limits.describe();
        best["conditionRevision"]=p.conditions.revision;
        best["conditionsVerified"]=!captureGap&&best.value("sameRoute",true);
        if(!last.before.empty()&&!last.before.front().picks.empty())
            best["detail"]["nextPicks"]=last.before.front().picks;
        if(compareOpenings||!field(best,"selectionGroups").empty())
            best["priorityKey"]={-incumbent.major,incumbent.score,incumbent.minor};
        if(best.contains("mission"))best["detail"]["mission"]=best["mission"];
        if(tops){
            best["detail"]["tops"]=best["tops"];
            best["detail"]["target"]=target;
        }
        if(!replanReason.empty())best["replanReason"]=replanReason;
        best["warnings"]=p.warnings;
        best["incomplete"]=incomplete||captureGap;
        p.annotateCompetition(best);
        best["deviation"]=deviation;
        string difference;
        for(auto& term:std::initializer_list<std::pair<string,string>>{
             {"hand","手牌"},{"drinks","饮料"},{"hp","体力"},{"score","分数"},{"buff","增益"},
             {"rng","随机状态"},{"support","支援强化"},{"stance","姿态"},{"direct","直接姿态变化次数"},{"growth","卡牌成长"},
             {"enthusiasm","热意"},{"timers","延迟效果"},{"cost","出牌消耗"}}){
            if(changes.find(term.first)!=string::npos)difference+=(difference.empty()?"":"、")+term.second;
        }
        best["difference"]=difference;
        std::vector<const Plan*> ranked;
        for(auto& entry:plans)ranked.push_back(&entry.second);
        std::stable_sort(ranked.begin(),ranked.end(),[](auto a,auto b){return a->quality.beats(b->quality);});
        auto& options=best["comparisons"]=Json::array();
        reserves.clear();
        for(auto plan:ranked){
            options.push_back(Json{{"next",plan->advice},{"score",plan->forecast},
                {"samples",samples[BatchResult::key(plan->path.front())]}});
            if(compareOpenings)options.back().update(Json{{"firstCard",plan->firstCard},{"hp",plan->hp},{"drinks",plan->drinks},{"reward",plan->reward},
                {"recommended",plan->advice==last.advice}});
            if(reserves.size()<6&&plan->advice!=last.advice)reserves.push_back(*plan);
        }
        if(issued&&best.contains("selectionGroups")&&!*issued){
            auto snapshot=std::make_shared<Plan>(last);
            snapshot->publishedData=p.release;
            snapshot->publishedRevision=p.conditions.revision;
            *issued=std::move(snapshot);
        }
        send(best);
    };
    struct DirectRange { int64_t low,high; bool stable=true,sameTasks=true; };
    // Replay the same instances and selections under every possible trigger
    // count. Worker probes can stop at a miss; display needs the full range.
    auto checkDirect=[&](Plan& candidate,const Json& nominal,DirectRange& range,bool probe){
        for(auto d=p.directLow;d<=p.directHigh;++d){
            if(!current())return false;
            if(d==p.core->g.st.direct_stance_change_count)continue;
            RouteValue alternate;
            auto alt=replay(p,candidate.path,keep,nullptr,&candidate,0,nullptr,nullptr,false,d,&alternate);
            if(!alt.is_object()||(restricted&&!flag(alt,"conditionsMet"))){
                if(probe||restricted)return false;
                range.stable=false;
                continue;
            }
            const auto score=num(alt,"score");
            if(taskSearch){
                const auto& a=field(alt,"mission");
                const auto& b=field(nominal,"mission");
                if(num(a,"stars")!=num(b,"stars")||num(a,"completed")!=num(b,"completed")||
                   flag(a,"complete")!=flag(b,"complete")||str(a,"reason")!=str(b,"reason"))
                    range.sameTasks=false;
                candidate.quality.major=std::max(candidate.quality.major,alternate.major);
            }
            if(probe&&(score<target||p.tops.needsFullResult(alt)))return false;
            range.low=std::min(range.low,score);
            range.high=std::max(range.high,score);
        }
        return true;
    };
    size_t futureStep=1;
    auto accept=[&](const Route& path,int64_t expected=-1,const Plan* prior=nullptr,size_t offset=0,bool repair=false,
                    const Plan* prefix=nullptr){
        SOLVER_STAGE("evaluate","replay");
        Plan candidate;
        auto r=replay(p,path,keep,&candidate,prior,offset,prior&&!repair?&resume:nullptr,prior&&!repair?&failure:nullptr,
                      repair,-1,nullptr,prefix);
        if(!r.is_object()||!current()){++rejected;return;}
        const int64_t score=num(r,"score");
        if(expected>=0&&score!=expected){++rejected;return;}
        if(restricted&&!flag(r,"conditionsMet")){
            ++misses;
            if(candidate.quality.beats(nearQuality)){
                nearQuality=candidate.quality;
                if(bestScore<0)nearPlan=std::move(candidate);
                nearest={{"score",score},{"hp",num(r,"hp")},{"drinks",num(r,"drinks")},
                    {"hpShortfall",std::max<int64_t>(0,p.tops.limits.minimumHp-num(r,"hp"))},
                    {"scoreSplit",field(r,"scoreSplit")},{"gap",nearQuality.major}};
            }
            return;
        }
        ++verified;
        if(firstValid<0)firstValid=nowSec()-started;
        candidate.forecast=score;
        if(compareOpenings){
            candidate.hp=num(r,"hp");candidate.drinks=num(r,"drinks");
            candidate.reward=num(field(r,"tops"),"reward");
        }
        const int key=BatchResult::key(candidate.path.front());
        const bool verifyGoal=uncertain&&(target>0||taskSearch||restricted);
        if(!verifyGoal){
            if(candidate.quality.beats(plans[key].quality))plans[key]=candidate;
            if(!candidate.quality.beats(incumbent))return;
        }
        if(uncertain){
            DirectRange range{score,score};
            if(!checkDirect(candidate,r,range,false)){
                --verified;++rejected;if(restricted)++misses;
                if(verified==0)firstValid=-1;
                return;
            }
            const auto& [low,high,stable,sameTasks]=range;
            if(taskSearch)r["missionVerified"]=sameTasks&&stable;
            r["scoreLow"]=low;r["scoreHigh"]=high;r["sameRoute"]=stable;
            r["targetVerified"]=stable&&low>=target;
            if(verifyGoal){
                // A nominal score cannot displace a route which reaches the
                // threshold under every still-possible trigger count.
                if(!stable)candidate.quality.major=2;
                else if(low<target&&!taskSearch)candidate.quality.major=1;
                auto& choice=plans[key];
                if(choice.forecast<0||candidate.quality.beats(choice.quality))choice=candidate;
                if(bestScore>=0&&!candidate.quality.beats(incumbent))return;
            }
        }
        if(!captureGap&&!compareOpenings&&target>0&&bestScore>=target&&best.value("targetVerified",true))return;
        improvedAt=nowSec();
        if(prior&&!repair){
            resume="replayed";
            rebound=prior->rebound;substituted=prior->substituted;
            selectionSwaps=prior->selectionSwaps;
            if(substituted)deviation.clear();
        }
        incumbent=candidate.quality;
        bestScore=score;
        best=std::move(r);best["state"]="search";best["branches"]=branches;best["warnings"]=p.warnings;
        best["seconds"]=nowSec()-started;
        best["budget"]=extend?0:budget;
        best["firstCard"]=candidate.firstCard;
        best["resume"]=resume;best["drift"]=changes;best["advanced"]=advanced;
        best["previousScore"]=previousScore;
        best["source"]=repair?"repaired":prior?"inherited":replanning?"replanned":"search";
        best["detail"]=detail();
        if(incomplete)best["incomplete"]=true;
        if(!changes.empty())best["note"]="实测局面与上次预测有差异，已按当前局面复算";
        if(futureStep>1)futureStep=resumePickSearch(last,candidate,futureStep);
        last=std::move(candidate);
        if(issued)issued->reset();
        if(!repair&&!p.tops.carry)publish();
    };
    auto fallback=std::move(reserves);
    const auto confirmed=confirmedSelections();
    auto withSelection=[&](const Plan& prior,size_t i,const Checkpoint& live)->std::unique_ptr<Plan>{
        if(i!=1||!confirmed||!prior.opening||confirmed->key!=prior.opening->key)return {};
        auto copy=std::make_unique<Plan>(prior);
        if(!copy->align(i,live,playedSince(prior),confirmed.get(),&p.row))return {};
        return copy;
    };
    auto retryAlternative=[&](Plan& prior,size_t i,const Checkpoint& live){
        auto mapped=withSelection(prior,i,live);
        const bool original=prior.align(i,live,playedSince(prior));
        if(!original&&!mapped)return false;
        Route tail(prior.path.begin()+i,prior.path.end());
        if(mapped)accept(tail,-1,mapped.get(),i,true);
        if(original)accept(tail,-1,&prior,i,true);
        return true;
    };
    if(last.sameExam(row)){
        const Checkpoint observed(*p.core,true);
        resume="unaligned";
        for(size_t i=0;i<last.before.size();++i){
            const auto& predicted=last.before[i];
            if(predicted.turn!=observed.turn||predicted.played!=observed.played)continue;
            changes=predicted.changes(observed);
            if(predicted.rng!=observed.rng)
                observedRng={{"expected",predicted.rng},{"actual",observed.rng},{"turn",observed.turn}};
            auto mapped=withSelection(last,i,observed);
            auto aligned=last;
            const bool original=aligned.align(i,observed,playedSince(last));
            if(!original&&!mapped)continue;
            if(different&&last.firstCard!=actual&&!aligned.substituted)continue;
            const auto describe=[&](const Plan& plan){
                auto drift=plan.before[i].changes(observed);
                // Total changes include passive effects and cannot establish a direct mismatch.
                if(string(p.directSource)!="total"&&plan.before[i].direct!=observed.direct)
                    drift+=drift.empty()?"direct":",direct";
                return drift;
            };
            changes=describe(mapped?*mapped:aligned);
            if(predicted.costs!=observed.costs)
                costChange={{"expected",predicted.costs},{"actual",observed.costs}};
            advanced=int(i);
            Route suffix(aligned.path.begin()+i,aligned.path.end());
            // The actual choice can change which copy will be drawn first.
            // Replay both legal suffixes from the live state. Neither the
            // mapping nor the old score establishes which one is better.
            if(mapped)accept(suffix,-1,mapped.get(),i);
            if(original){
                if(mapped){changes=describe(aligned);failure=ReplayFailure{};}
                accept(suffix,-1,&aligned,i);
                if(mapped&&bestScore>=0){
                    resume="replayed";changes=str(best,"drift");failure=ReplayFailure{};
                }
            }
            break;
        }
    }
    if(auto opening=takeSelectorPlan(p);opening&&current()){
        Checkpoint live(*p.core);
        if(!opening->before.empty()&&opening->align(0,live)){
            const int prior=verified;
            accept(opening->path,-1,opening.get(),0,true);
            if(verified>prior&&bestScore>=0&&last.path==opening->path)resume="replayed";
        }
    }
    SOLVER_TRACE("route.resume status=%s advanced=%d diff=%s score=%lld",resume.c_str(),advanced,
        changes.empty()?"none":changes.c_str(),(long long)bestScore);
    if(!current())return;
    if(bestScore>=0&&current()){
        // Recheck stored alternatives on the new snapshot, even when the
        // incumbent survived. Every option must still finish legally.
        for(auto& other:fallback){
            if(!other.sameExam(row)||!current())continue;
            Checkpoint live(*p.core);
            for(size_t i=0;i<other.before.size();++i){
                if(retryAlternative(other,i,live))break;
            }
        }
        if(bestScore>initial)publish();
    }
    if(bestScore<0&&last.sameExam(row)&&current()){
        // Try nearby continuations before normal search. Never use old slot
        // numbers directly. Replay remaps each card, checks picks and legality,
        // and accepts only a complete finish from the live snapshot.
        Plan old=last;
        Checkpoint live(*p.core);
        const double deadline=nowSec()+std::min(.16,budget*.035);
        auto ready=[&]{return current()&&nowSec()<deadline;};
        size_t start=0;
        for(auto& other:fallback){
            if(!other.sameExam(row)||!ready())continue;
            for(size_t j=0;j<other.before.size();++j){
                if(retryAlternative(other,j,live))break;
            }
        }
        while(start<old.before.size()&&old.before[start].played<live.played)++start;
        if(start) --start;
        for(size_t i=start;i<old.path.size()&&i<start+8&&ready();++i){
            if(old.before[i].generated)continue;
            Plan trial;
            trial.path.assign(old.path.begin()+i,old.path.end());
            trial.before.assign(old.before.begin()+i,old.before.end());
            accept(trial.path,-1,&trial,0,true);
            for(size_t j=1;j<trial.path.size()&&j<=5&&ready();++j){
                std::swap(trial.path[0],trial.path[j]);
                std::swap(trial.before[0],trial.before[j]);
                accept(trial.path,-1,&trial,0,true);
                std::swap(trial.path[0],trial.path[j]);
                std::swap(trial.before[0],trial.before[j]);
            }
            // A different play may leave an extra action before the next turn.
            trial.before.insert(trial.before.begin(),live);
            trial.path.insert(trial.path.begin(),0);
            for(size_t k=0;k<live.hand.size()&&ready();++k){
                trial.path[0]=(2<<8)|int(k);
                accept(trial.path,-1,&trial,0,true);
            }
        }
        if(!current())return;
        // Do not flash a failure between validating the old plan and its
        // alternatives. Every accepted route has replayed to completion.
        if(bestScore>=0)publish();
        else{
            replanning=true;
            replanReason=!deviation.empty()?deviation:failure.explanation(resume,changes,p.supportGap);
            if(!costChange.is_null()&&deviation.empty())replanReason+=" · 出牌消耗有变化";
            send(Json{{"state","replanning"},{"resume",resume},{"previousScore",previousScore},
                      {"deviation",deviation},{"note",replanReason},{"replanReason",replanReason},
                      {"drift",changes},{"captureWarning",equipmentNote},{"incomplete",captureGap},{"detail",detail()}});
        }
    }
    if(!current())return;
    auto rules=std::make_unique<RuleTable>();
    if(target>0&&!compareOpenings){
        auto& goal=rules->r[rules->n++];
        goal.mode=RT_MS_GOAL;goal.target=RT_T_NONE;goal.field=RT_F_SCORE;goal.value=target;goal.weight=1;
        rules->has_milestones=1;
    }
    if(keep){
        auto& rule=rules->r[rules->n++];
        rule.abs_mask=~uint64_t(0);rule.mode=RT_FORBID;rule.target=RT_T_DRINK;
    }
    PriorTable prior{};

    // TOPS considers every opening in the first batch, including lower cost
    // routes to the same cap. Audition 10 spends the remaining budget scoring.
    auto reached=[&]{return bestScore>=0&&!captureGap&&(!compareOpenings||compared)&&goal==1&&
        !p.tops.needsFullResult(best)&&
        (qualified||(targetAboveLimit&&bestScore>=p.rd.score_cap&&!uncertain)||
        (target>0&&bestScore>=target&&best.value("targetVerified",true)));};
    double end=extend?std::numeric_limits<double>::infinity():started+budget;
    // Exhaust small endgames, including mandatory single-card selections.
    // Cache only completely solved states within this request. Unknown selection
    // semantics or a budget cutoff always fall through to ordinary search.
    if(!reached()&&p.core->g.st.turn+1>=p.rd.limit_turn+p.core->g.st.extra_turns){
        Route trail;
        struct Finish : RouteValue { Route tail; };
        std::map<string,Finish> cache;
        size_t cacheBytes=0;
        const int maxNodes=std::min(5000,600+budget*180);
        const double until=std::min(end,nowSec()+std::clamp(budget*.06,.12,.50));
        auto enumerate=[&](auto&& visit,Core& root,Finish& winner)->bool{
            if(!current()||reached()||++enumerated>maxNodes||trail.size()>12||nowSec()>=until)return false;
            if(root.g.s_finished){
                const int before=verified,errors=rejected,failed=misses;
                accept(trail,root.g.st.score);
                if(!current()||errors!=rejected)return false;
                if(verified==before){
                    // A complete, replayable route outside the user's limits
                    // only rules out this leaf. Its siblings may still qualify.
                    if(!restricted||misses==failed)return false;
                    ++hybrid.endgamePruned;
                    return true;
                }
                static_cast<RouteValue&>(winner)=p.tops.value(root);
                return true;
            }
            // Different prefixes can diverge at an alternative trigger count,
            // even if their nominal states agree. Evaluate those separately.
            string key;
            if(!uncertain)key=decisionKey(root);
            if(auto it=cache.find(key);it!=cache.end()){
                winner=it->second;
                if(winner.score>=0){
                    auto full=trail;
                    full.insert(full.end(),winner.tail.begin(),winner.tail.end());
                    const int before=verified;
                    accept(full,winner.score);
                    if(before==verified)return false;
                }
                ++cacheHits;++hybrid.mergedStates;return true;
            }
            bool visited=false;
            int32_t actions[32]{};
            const int count=legal_actions(&root,actions);
            auto copy=std::make_unique<Core>();
            auto trace=std::make_unique<BindLog>();
            for(int k=0;k<count;++k){
                const int kind=actions[k]>>8,index=actions[k]&255;
                if(keep&&kind==1)continue;
                int variants=1;
                bool explicitPick=false;
                for(int pick=-1;pick<variants;++pick){
                    if(pick>=0&&!explicitPick)break;
                    core_copy(copy.get(),&root);copy->blog=trace.get();
                    trace->n_selects=trace->n_events=trace->overflow=0;
                    uint16_t action=uint16_t(((kind==0?2:kind==1?0:1)<<8)|index);
                    auto& q=copy->g.st.select_index_queue;
                    if(q.n)return false;
                    if(pick>=0){
                        q.n=1;q.len[0]=1;q.v[0][0]=pick;
                        action=uint16_t(((8+pick)<<8)|(kind==0?128:0)|index);
                    }
                    if(session_step(copy.get(),kind,index)||q.n||trace->overflow||copy->unsup)return false;
                    if(trace->n_selects){
                        const auto& s=trace->selects[0];
                        if(trace->n_selects!=1||s.pick_min!=1||s.pick_max!=1||s.n_picked!=1||
                           s.n_cand<1||s.n_cand>240||kind==2||index>=16)return false;
                        if(pick<0){explicitPick=true;variants=s.n_cand;continue;}
                        if(s.n_cand!=variants||s.picked[0].n!=s.cand[pick].n||
                           s.picked[0].g!=s.cand[pick].g)return false;
                    }else if(pick>=0)return false;
                    trail.push_back(action);
                    Finish child;
                    const bool ok=visit(visit,*copy,child);
                    trail.pop_back();
                    if(!ok)return false;
                    visited=true;
                    if(child.beats(winner)){
                        winner=std::move(child);
                        winner.tail.insert(winner.tail.begin(),action);
                    }
                }
            }
            if(!visited)return false;
            if(!key.empty()&&cacheBytes+key.capacity()<=4u*1024*1024){
                cacheBytes+=key.capacity();
                cache.emplace(std::move(key),winner);
            }
            return true;
        };
        auto root=std::make_unique<Core>(*p.core);
        Finish winner;
        if(enumerate(enumerate,*root,winner)&&current()&&(bestScore>=0||(restricted&&misses))){
            end=started;compared=true;exhausted=true;
            if(bestScore>=0)best["endgameComplete"]=true;
        }
    }
    double progress=started;
    if(reached())end=started;
    bool skipGreedy=false;
    int failedBatches=0;
    const int turnsLeft=int(p.rd.limit_turn+p.core->g.st.extra_turns-p.core->g.st.turn);
    std::map<int,int> probes;
    std::map<int,uint32_t> continuations;
    auto explore=[&](SearchParams params,int rotation,const Core* subtree=nullptr){
        auto trial=std::make_unique<BatchResult>();
        if(!subtree&&uncertain&&(target>0||restricted)){
            // Runs synchronously inside the native search's time slice. Keep
            // each plan local, including when two workers inspect one opening.
            trial->target=target;
            trial->verify=[&](const Route& path,int64_t score){
                if(!current())return false;
                Plan candidate;
                auto nominal=replay(p,path,keep,&candidate);
                if(!nominal.is_object()||num(nominal,"score")!=score||p.tops.needsFullResult(nominal)||
                   (restricted&&!flag(nominal,"conditionsMet")))return false;
                DirectRange range{score,score};
                return checkDirect(candidate,nominal,range,true);
            };
        }
        trial->rotation=rotation;
        if(!subtree){trial->probes=probes;trial->continuations=continuations;}
        if(compareOpenings){trial->tops=&p.tops;trial->openingTurn=subtree?subtree->g.st.turn:p.core->g.st.turn;}
        auto s=std::make_unique<Search>();
        s->P=&params;s->res=&trial->result;s->root=subtree?subtree:p.core.get();s->prior=&prior;
        s->observe=BatchResult::observe;s->opening=BatchResult::opening;s->observer=trial.get();
        if(rules->n)s->rules=rules.get();
        s->now=searchClock;s->started=nowSec();
        struct ResetClock { ~ResetClock(){activeRequest=nullptr;} } resetClock;
        std::function<bool()> seeking;
        if(!captureGap&&!compareOpenings&&target>0&&!uncertain&&rejected==0){
            seeking=[&]{return current()&&trial->highest<target;};
            activeRequest=&seeking;
        }else activeRequest=&current;
        policy_search_native(s.get());
        return trial;
    };
    // Search from a real decision boundary, but verify a proposed improvement
    // against the entire observation, including every earlier selection.
    auto refine=[&](const Core& child,const Plan& prefix,double until,int pass,bool selection){
        RouteValue value;
        auto verify=[&](const Route& suffix,RouteValue v){
            Route route=prefix.path;
            route.insert(route.end(),suffix.begin(),suffix.end());
            const auto before=verified,failed=misses,errors=rejected;
            accept(route,v.score,nullptr,0,false,&prefix);
            if(selection)selectionVerified+=verified-before;
            if(errors==rejected&&(verified>before||misses>failed)&&v.beats(value))value=v;
            return before!=verified;
        };
        if(!current()||nowSec()>=until)return value;
        if(child.g.s_finished){verify({},p.tops.value(child));return value;}
        SearchParams opts{};
        const auto& methods=profile.passes;
        const Method method=methods.empty()?Method{}:methods[size_t(pass)%methods.size()].normal;
        opts.seed=182+104729LL*(1+(batch+pass)%2000000000);
        opts.variant=method.variant==3?(child.M==&p.db.refine?1:2):method.variant;
        opts.levels=pass%2?3:2;opts.iterations=method.iterations;opts.stabilization=method.stabilize;
        opts.repetition_limit=method.repeat;opts.persist_policy=1;opts.pick_variants=std::max(1,method.picks);
        opts.transitions=-1;
        opts.deadline=std::max(0.,until-nowSec());
        auto trial=explore(opts,pass,&child);
        rollouts+=trial->result.rollouts;
        samples[BatchResult::key(prefix.path.front())]+=trial->total;
        std::vector<const BatchResult::Path*> paths;
        for(const auto& [_,bucket]:trial->moves)
            for(const auto& pick:bucket.best)if(pick.score>=0)paths.push_back(&pick);
        std::stable_sort(paths.begin(),paths.end(),[](auto a,auto b){return a->beats(*b);});
        for(auto path:paths){
            if(!current()||nowSec()>=end)break;
            if(verify(path->path,*path)&&!uncertain)break;
            if(value.score>=0&&value.major>0)break;
        }
        return value;
    };
    auto searchPicks=[&](const Core& root,int kind,int index,Plan& prefix,double until){
        prefix.path.push_back(acode(kind==0?2:kind==1?0:1,index));
        prefix.before.emplace_back(root,false);
        const auto ready=[&](){return current()&&!reached()&&nowSec()<until;};
        auto runChoice=[&](const Core& child,const BindLog& log,int pass,double slice){
            auto& step=prefix.before.back();
            step.picks.clear();step.pickEffects.clear();step.branchable=false;
            for(int i=0;i<log.n_selects;++i)step.addGroup(log.selects[i]);
            return refine(child,prefix,std::min(until,nowSec()+slice),pass,true);
        };
        // Cover different instances and combinations before concentrating
        // effort on promising continuations. Keep ordinals, not Core copies.
        struct Pick { SelectionTrace::Prefix answers; RouteValue value; };
        std::vector<Pick> frontier;
        const double slice=std::min(.008,budget*.0009);
        const auto tryGroup=[&](const Core& child,const SelectionTrace& log){
            ++selectionTrials;
            const auto value=runChoice(child,log,0,slice);
            if(child.g.s_finished)return;
            auto answers=log.path;answers.kept=log.depth;
            auto at=std::find_if(frontier.begin(),frontier.end(),[&](const Pick& x){return value.beats(x.value);});
            frontier.insert(at,{answers,value});
            if(frontier.size()>8)frontier.pop_back();
        };
        const int cap=int((2u*1024*1024)/sizeof(SelectionTrace::Prefix));
        if(!visitSelections(root,kind,index,cap,ready,tryGroup))++selectionLimited;
        if(!frontier.empty()&&ready()){
            auto child=std::make_unique<Core>();
            auto log=std::make_unique<SelectionTrace>();
            for(int pass=1;pass<=2&&ready();++pass){
                const size_t count=std::min<size_t>(pass==1?4:2,frontier.size());
                for(size_t i=0;i<count&&ready();++i){
                    core_copy(child.get(),&root);
                    log->begin();log->path=frontier[i].answers;
                    child->blog=log.get();child->select_cb=&SelectionTrace::select;
                    const int rc=session_step(child.get(),kind,index);
                    child->blog=nullptr;child->select_cb=nullptr;
                    if(rc||child->unsup||log->overflow||log->invalid||log->depth!=log->path.kept||
                       log->n_selects!=log->depth)continue;
                    const auto value=runChoice(*child,*log,pass,std::min(slice*pass*2,(until-nowSec())/(count-i)));
                    if(value.beats(frontier[i].value))frontier[i].value=value;
                }
                std::stable_sort(frontier.begin(),frontier.end(),[](const Pick& a,const Pick& b){
                    return a.value.beats(b.value);
                });
            }
        }
        prefix.path.pop_back();
        prefix.before.pop_back();
    };
    if(!manualActions.empty()&&current()&&!reached()&&nowSec()<end){
        Plan prefix;
        const auto stop=std::min(end,nowSec()+std::min(4.,budget*.35));
        size_t remaining=manualActions.size();
        for(int a:manualActions){
            const auto now=nowSec();
            if(now>=stop||!current())break;
            searchPicks(*p.core,a>>8,a&255,prefix,now+(stop-now)/remaining--);
        }
    }
    // Give later optional and multi-pick actions on the leading route a
    // bounded share of the same budget. Copy the prefix before publishing:
    // accepting an improved branch replaces last.
    // On a short clock many later prompts can otherwise crowd out a
    // fresh root search. The actual open dialog has its own full budget.
    double futureTime=std::min(2.,budget*.09);
    auto improveLaterPicks=[&](){
        while(futureTime>0&&nowSec()<end&&current()){
            const auto& seed=bestScore>=0?last:nearPlan;
            if(futureStep>=seed.before.size())break;
            const size_t i=futureStep++;
            if(!seed.before[i].branchable)continue;
            const double begin=nowSec();
            auto root=std::make_unique<Core>();
            Plan prefix;
            prefix.path.assign(seed.path.begin(),seed.path.begin()+i);
            prefix.before.assign(seed.before.begin(),seed.before.begin()+i);
            auto a=seed.path[i];
            if(!replay(p,prefix.path,keep,nullptr,&seed,0,nullptr,nullptr,false,-1,nullptr,nullptr,root.get()).is_boolean())return;
            if((a>>8)>=8)a=acode((a&128)?2:0,a&15);
            searchPicks(*root,(a>>8)==2?0:(a>>8)==0?1:2,a&255,prefix,std::min(end,begin+futureTime));
            futureTime-=nowSec()-begin;
        }
    };
    // Alternate short endgame repairs with wider re-searches. Rebuild the
    // prefix from the current winner every time: a successful repair replaces
    // last, and a merely promising but infeasible route never replaces it.
    auto improveSuffix=[&](int run){
        const auto& seed=bestScore>=0?last:nearPlan;
        const auto n=seed.before.size();
        if(n<4||seed.path.size()!=n||run>=6||nowSec()>=end)return;
        const double until=std::min(end,nowSec()+std::min(.14,budget*.012));
        const int fractions[]={65,35,80,50,20,60};
        size_t cut=n*fractions[run]/100;
        if(run==0||run==2){
            int turns=run==0?3:2;
            for(size_t i=n-1;i>0;--i){
                if(seed.before[i].turn!=seed.before[i-1].turn&&--turns==1){cut=i;break;}
            }
        }
        cut=std::clamp<size_t>(cut,1,n-2);
        Plan prefix;
        prefix.path.assign(seed.path.begin(),seed.path.begin()+cut);
        prefix.before.assign(seed.before.begin(),seed.before.begin()+cut);
        auto root=std::make_unique<Core>();
        if(!replay(p,prefix.path,keep,nullptr,&seed,0,nullptr,nullptr,false,-1,nullptr,nullptr,root.get()).is_boolean()||
           root->g.s_finished||nowSec()>=until)return;
        ++hybrid.suffixSearches;
        const auto before=incumbent;
        refine(*root,prefix,until,run+1,false);
        if(incumbent.beats(before))++hybrid.suffixWins;
    };
    if(turnsLeft>1&&!reached()&&current()&&nowSec()<end){
        const auto until=std::min(end,nowSec()+std::min(.24,budget*.035));
        auto ready=[&](){return current()&&!reached()&&nowSec()<until;};
        beamSearch(p,keep,budget<=3?12:24,hybrid,ready,[&](const Route& path,RouteValue value){
            if(!value.beats(incumbent)||(value.major>0&&!value.beats(nearQuality)))return;
            const auto previous=incumbent;
            accept(path,value.score);
            if(incumbent.beats(previous))++hybrid.beamWins;
        });
    }
    for(int run=0;current()&&nowSec()<end;++run){
        SearchParams options{};
        options.seed=182+int64_t((batch*65537+run+1)%2000000000)*104729;
        Method method;
        if(!profile.passes.empty()){
            auto& pass=profile.passes[size_t(run)%profile.passes.size()];
            method=(run>0&&target>0&&bestScore<target)?pass.behind:pass.normal;
        }
        options.variant=method.variant==3?(p.core->M==&p.db.refine?1:2):method.variant;
        // Reserve time for independent restarts on short clocks. Keep
        // the first depth-3 worker even on a sub-second slice.
        const double slice=method.ms?std::max(.05,method.ms/1000.):
            budget<=3?(run==0?.20:run==1?.35:.65):(run?1.2:0.35);
        const auto remaining=std::max(0.,end-nowSec());
        options.transitions=-1;options.deadline=std::min(slice,remaining);
        if(!method.ms&&budget<=3&&turnsLeft>1&&run>=2&&remaining>=.55){
            // Leave enough time for one more independently seeded restart
            // with both workers, even after re-evaluating the best suffix.
            options.deadline=std::min(options.deadline,remaining-.24);
        }
        options.levels=method.levels?method.levels:(options.deadline>=1?3:2);
        if(budget<=3&&!method.levels&&run%2==0)options.levels=3;
        options.iterations=method.iterations;options.stabilization=method.stabilize;
        options.repetition_limit=method.repeat;options.persist_policy=1;options.pick_variants=std::max(1,method.picks);
        options.skip_failed_greedy=skipGreedy;
        SOLVER_STAGE("search","policy_search_native",run);
        std::unique_ptr<BatchResult> results[2];
#if defined(_WIN32)
        // Independent policy, random state and simulation. Only read the root;
        // join before publishing or leaving the request (including cancellation).
        std::future<std::unique_ptr<BatchResult>> parallel;
        if(std::thread::hardware_concurrency()>=4&&options.deadline>=.15&&turnsLeft>1){
            auto extra=options;extra.seed+=32452843;
            extra.levels=options.levels==3?2:3;
            try{parallel=std::async(std::launch::async,explore,extra,run+1);workers=2;}
            catch(const std::system_error&){workers=1;}
        }
#endif
        results[0]=explore(options,run);
#if defined(_WIN32)
        if(parallel.valid())results[1]=parallel.get();
#endif
        if(!current())return;
        bool success=false,trivial=true;
        std::map<int,BatchResult::Bucket> moves;
        for(auto& trial:results)if(trial){
            ++attempts;
            auto& res=trial->result;
            rollouts+=res.rollouts;
            if(res.expansions>1)trivial=false;
            if(res.status==0)success=true;
            else{
                ++unsupported;skipGreedy=true;
                if(!incomplete){
                    incomplete=true;
                    firstLine=res.unsup_line;firstInfo=res.unsup_info;
                    p.warn(firstInfo==59?"部分路线的出牌消耗变化种类超出限制":
                        res.status==1?"部分效果未能模拟，已跳过相关路线":"搜索达到引擎限制，结果仅供参考");
                    SOLVER_STAGE("search","incomplete",firstLine);
                    SOLVER_TRACE("unsupported line=%d info=%d",firstLine,firstInfo);
                }
            }
            for(auto& [first,n]:trial->probes)probes[first]=(std::max)(probes[first],n);
            for(auto& [first,seen]:trial->continuations)continuations[first]|=seen;
            for(auto& entry:trial->moves){
                auto& saved=moves[entry.first];
                samples[entry.first]+=entry.second.visits;
                saved.merge(entry.second);
            }
        }
        // Merge complete rollouts in descending order. Lower-scoring choices
        // remain available for comparison without flashing as recommendations.
        std::vector<BatchResult::Bucket*> ranked;
        for(auto& entry:moves)ranked.push_back(&entry.second);
        std::stable_sort(ranked.begin(),ranked.end(),[](auto a,auto b){return a->best[0].beats(b->best[0]);});
        for(auto group:ranked){
            int failed=0;
            for(auto& item:group->best){
                if(!current())return;
                if(item.score<0)break;
                const int before=verified;
                accept(item.path,item.score);
                if(verified==before){++failed;continue;}
                if(failed){++recovered;failed=0;}
                if(!uncertain||(target<=0&&!taskSearch&&!restricted))break;
            }
            if(group->hasAlternative()){
                if(!current())return;
                accept(group->stable.path,group->stable.score);
            }
        }
        if(!reached())improveLaterPicks();
        if(current()&&!reached())improveSuffix(run);
        if(compareOpenings&&success){
            std::map<int,bool> openings;
            for(const auto& entry:plans){
                const int a=entry.first;
                openings[(a>>8)>=8?((a&128)?512:0)|(a&15):a]=true;
            }
            compared=openings.size()>=branches.size();
        }
        if(reached())break;
        if(!success){
            // A bad simulation must not exhaust the retries in a few milliseconds.
            // Bound persistent failure, including continuous search.
            ++failedBatches;
            if(failedBatches>=std::max(12,profile.retries*3)&&
               (nowSec()-started>=std::min(2.,double(budget))||failedBatches>=128))break;
        }else failedBatches=0;
        if(bestScore>=0&&nowSec()-progress>=1.0){
            progress=nowSec();publish();
        }
        if(success&&(trivial||(!best.empty()&&best["route"].size()==1&&branches.size()==1)))break;
        if(!extend&&bestScore>=0&&!p.tops.needsFullResult(best)&&turnsLeft<=2&&branches.size()<=2&&best["route"].size()<=4&&
           nowSec()-improvedAt>=std::clamp(budget*.75,4.,30.)){
            best["earlyStop"]="近期未提升 · 可继续搜索";break;
        }
    }
    if(!current())return;
    SOLVER_TRACE("replay step=%d expected=%d actual=%d pack=%d",failure.step,failure.expected,failure.actual,p.db.revision);
    SOLVER_TRACE("search attempts=%d unsupported=%d line=%d info=%d ms=%d",attempts,unsupported,firstLine,firstInfo,int((nowSec()-started)*1000));
    if(bestScore<0&&restricted){
        last=Plan{};reserves.clear();
        Json out={{"state","unmet"},{"score",-1},{"conditionsMet",false},{"targetMet",false},
            {"conditionRevision",p.conditions.revision},{"requirements",p.tops.limits.describe()},
            {"note",misses?"本次未找到符合条件的路线":"未找到可核验的完整路线"},
            {"closest",nearest},{"seconds",nowSec()-started},{"detail",detail()},
            {"warnings",p.warnings},{"incomplete",true}};
        if(exhausted){
            out["endgameComplete"]=true;out["stopReason"]="exhausted";
            out["note"]="剩余路线均不符合条件";out["incomplete"]=captureGap;
        }
        if(current())send(std::move(out));
        return;
    }
    if(bestScore<0)throw Error(incomplete ? p.warnings.back()+" ("+to_string(firstLine)+"/"+to_string(firstInfo)+", "+to_string(attempts)+" 次)" : "当前局面未找到可回放的完整路线");
    best["detail"]=detail();
    if(incomplete){best["incomplete"]=true;best["warnings"]=p.warnings;}
    SOLVER_STAGE("result","publish");
    best["seconds"]=nowSec()-started;
    stopReason=reached()?(targetAboveLimit?"cap":"target"):best.value("endgameComplete",false)?"exhausted":
        best.contains("earlyStop")?"plateau":nowSec()>=end?"budget":failedBatches?"limited":"single";
    best["state"]="done";publish();
}
} // namespace ExamMobile
