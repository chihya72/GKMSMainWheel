#pragma once
#include <set>

namespace ExamMobile {
namespace PickCoverage {
using Ids=std::vector<int>;
using Answers=std::set<Ids>;
constexpr auto basic="p_card-00-act-0_001";
constexpr auto mental="p_card-00-men-0_003";
constexpr auto alpha="p_card-01-ref-1_099";
constexpr auto neo="p_card-03-ido-3_193";
constexpr auto handHold="p_card-03-men-0_050";

inline Json emptyRow(const Json& seed){
    auto row=seed;
    row.update(Json{{"game",-1},{"turn",2},{"stamina",40},{"maxStamina",40},
        {"block",0},{"isTurnCardPlayEnd",false},{"playableValueAddCount",1},
        {"currentTurnTotalConsumeStamina",0},{"cards",Json::object()}});
    for(auto key:{"hold","deck","grave","hand","lost","remove","currentTurnHandCardList",
                  "statusList","itemList","drinkList","supportCardList","refineMissions"})
        row[key]=Json::array();
    return row;
}
inline void add(Json& row,const string& zone,int instance,const string& card,int up=0){
    row[zone].push_back(instance);
    row["cards"][to_string(instance)]={{"id",card},{"up",up}};
    if(zone=="hand")row["currentTurnHandCardList"].push_back({{"id",card},{"upgradeCount",up}});
}

// Construct expected instances from the original search fields, independently
// of source_cards, matches_search and the compiled SearchRow.
struct Pool {
    Json row;
    Ids ids;
    Pool(const Json& seed,const Json& search,bool force,int count):row(emptyRow(seed)){
        const auto position=str(search,"cardPositionType");
        const auto& cards=field(search,"produceCardIds");
        const auto& categories=field(search,"cardCategories");
        const string target=!cards.empty()?alpha:!categories.empty()?mental:basic;
        const bool all=position=="ProduceCardPositionType_DeckAll";
        const bool hand=position=="ProduceCardPositionType_Hand";
        const bool lost=position=="ProduceCardPositionType_Lost";
        const bool mixed=position=="ProduceCardPositionType_DeckGrave";
        const bool retained=position=="ProduceCardPositionType_NotLost";
        if((!hand&&!lost&&!mixed&&!retained&&!all&&position!="ProduceCardPositionType_Deck")||
           (!cards.empty()&&cards!=Json::array({alpha}))||
           (!categories.empty()&&categories!=Json::array({"ProduceCardCategory_MentalSkill"}))||
           !field(search,"upgradeCounts").empty()||!field(search,"cardRarities").empty()||
           !field(search,"effectGroupIds").empty()||num(search,"limitCount")<0||
           str(search,"orderType")!="ProduceCardOrderType_Unknown")
            throw Error("缺少对应检索条件的独立样例");
        // Keep a valid snapshot even when no card is eligible. A removed
        // card cannot enter DeckAll. A force effect cannot force itself.
        add(row,"remove",1,target);
        if(!all)add(row,hand||lost?"deck":"lost",2,target);
        if(!cards.empty()||!categories.empty())add(row,lost?"lost":"deck",3,basic);
        if(force)add(row,"deck",4,neo);
        for(int i=0;i<count;++i){
            string zone=hand?"hand":lost?"lost":"deck";
            if(mixed)zone=i<(count+1)/2?"deck":"grave";
            if(all||retained){
                if(i==0)zone="hand";
                else if(i+1==count)zone=all?"lost":"hold";
                else if(i>count/2)zone="grave";
            }
            const int n=100-i;
            add(row,zone,n,target);
            ids.push_back(n);
        }
        if(all)std::sort(ids.begin(),ids.end());
        const size_t limit=size_t(num(search,"limitCount"));
        if(limit&&ids.size()>limit)ids.resize(limit);
    }
};

// Exhaustive subset oracle for small pools. It does not use the solver's
// combination ranking, traversal order or branch budget.
inline Answers combinations(const Ids& ids,int low,int high){
    Answers expected;
    if(ids.empty())return expected; // No prompt differs from a prompt answered with no cards.
    low=std::min(low,int(ids.size()));
    high=std::min(high?high:low,int(ids.size()));
    for(unsigned mask=0;mask<(1u<<ids.size());++mask){
        Ids answer;
        for(size_t i=0;i<ids.size();++i)if(mask&(1u<<i))answer.push_back(ids[i]);
        if(int(answer.size())>=low&&int(answer.size())<=high)expected.insert(std::move(answer));
    }
    return expected;
}
inline Ids instances(const CardNo* cards,int n){
    Ids ids;
    for(int i=0;i<n;++i)ids.push_back(cards[i].g?-1:cards[i].n);
    return ids;
}

struct Result {
    string id;
    Json& tests;
    int& scenarios;
    int pools=0,answers=0,steps=0,nested=0;
    bool positive=false,negative=false,boundary=false,failed=false;
    string unsupported;
    void expect(const string& label,int actual,int expected){
        failed|=actual!=expected;
        tests.push_back({{"case","Manual selection "+id+" "+label},{"id",id},{"table","effects"},
                         {"actual",actual},{"expected",expected},{"ok",actual==expected}});
    }
    Json record()const{
        const auto status=failed?"failed":!unsupported.empty()?"unsupported":!positive?"unmatched":
                          negative&&boundary?"verified":"executed";
        auto detail="直接调用效果测试 "+to_string(pools)+" 组候选池，观察到 "+to_string(answers)+" 种选择。";
        if(steps)detail+="另用原表卡牌或饮料完成 "+to_string(steps)+" 次操作枚举。";
        else detail+="未核实实战触发入口。";
        if(nested)detail+="嵌套选牌验证 "+to_string(nested)+" 条路径。";
        if(!unsupported.empty())detail+=unsupported;
        return {{"id",id},{"status",status},{"positive",positive},{"negative",negative},
                {"boundary",boundary},{"detail",detail},{"pools",pools},{"combinations",answers},
                {"actions",steps},{"nested",nested}};
    }
};

struct Sweep {
    int effect,search,low,high;
    const Ids& ids;
    Answers actual;
    bool valid=true;
    void observe(const BindLog& log){
        if(log.overflow||log.n_selects!=int(!ids.empty())){valid=false;return;}
        if(!log.n_selects)return;
        const auto& group=log.selects[0];
        valid&=group.effect==effect&&group.search==search&&group.pick_min==low&&group.pick_max==high&&
               instances(group.cand,group.n_cand)==ids;
        if(!actual.insert(instances(group.picked,group.n_picked)).second)valid=false;
    }
    bool check(Result& r,const string& name)const{
        const auto expected=combinations(ids,low,high);
        r.expect(name+" candidates, counts and unique instances",valid,1);
        r.expect(name+" legal answer count",int(actual.size()),int(expected.size()));
        r.expect(name+" exact answer sets",actual==expected,1);
        if(!ids.empty())r.expect(name+" optional skip",int(actual.count(Ids{})),low==0);
        return valid&&actual==expected;
    }
};

// Isolate the real effect, including any type-specific filtering, without
// assuming that a particular idol or equipped item can trigger it in a run.
inline void direct(const Json& seed,const Json& search,const Eff& e,int low,int high,
                   bool force,Result& r){
    const int large=str(search,"cardPositionType")=="ProduceCardPositionType_Hand"?5:12;
    std::set<int> sizes{0,1,large,std::min(5,large)};
    for(int n=1;n<=std::min(large,high+1);++n)sizes.insert(n);
    auto child=std::make_unique<Core>();
    for(int n:sizes){
        Pool pool(seed,search,force,n);
        Position p(pool.row);
        ++r.scenarios;
        Sweep sweep{e.id,e.search,low,high,pool.ids};
        auto trace=std::make_unique<SelectionTrace>();
        int remaining=1<<pool.ids.size();
        do{
            trace->begin();
            core_copy(child.get(),p.core.get());
            child->blog=trace.get();
            child->select_cb=&SelectionTrace::select;
            apply_effect(child.get(),&e,1000);
            if(child->unsup)throw Error("核心不支持该效果的候选测试，行号 "+to_string(child->unsup));
            if(trace->invalid||trace->depth!=trace->n_selects){sweep.valid=false;break;}
            sweep.observe(*trace);
        }while(trace->advance(--remaining));
        sweep.valid&=!trace->truncated;
        const bool correct=sweep.check(r,"raw pool "+to_string(n));
        ++r.pools;
        r.answers+=int(sweep.actual.size());
        if(n==0)r.negative=correct;
        if(!sweep.actual.empty()&&correct)r.positive=true;
        if(n==high&&correct)r.boundary=true;
    }
}

// These entries use unmodified card/drink links and actual session_step. The
// direct checks above also cover effects whose source requires a separate event.
struct Source {const char* suffix;const char* card;int up;int kind;};
inline void actions(const Json& seed,const Eff& e,int low,int high,Result& r){
    const Source sources[]={
        {"deck_grave-deck_first-select-0_2","p_card-01-ido-100_039",0,0},
        {"deck_grave-hold-select-0_2","p_card-03-men-3_060",0,0},
        {"deck_grave-hold-select-1_1","p_card-03-ido-3_107",0,0},
        {"deck_grave-hold-select-2_2","p_card-03-ido-3_117",1,0},
        {"deck-hold-select-1_1","p_card-03-sup-2_093",0,0},
        {"hand-hold-select-1_1",handHold,0,0},
        {"deck_grave-hand-select-1_1","pdrink_01-3-012",0,1},
        {"deck_grave-hold-select-1_1","pdrink_03-2-007",0,1},
        {"lost-p_card-01-ref-1_099-hand-select-1_1","pdrink_01-3-015",0,1}
    };
    for(const auto& source:sources){
        if(r.id!=string("e_effect-exam_card_move-p_card_search-")+source.suffix)continue;
        auto row=emptyRow(seed);
        const string card=source.card;
        row["planType"]=card.find("03-")!=string::npos?4:2;
        if(card=="p_card-03-sup-2_093"){
            row["idolStatusType"]=GK_STANCE_PRESERVATION;row["idolStatusStep"]=2;
        }
        if(card=="p_card-03-men-3_060")
            row["statusList"].push_back({{"class","FullPowerPointStatusEffect"},{"value",4}});
        if(source.kind==1)row["drinkList"].push_back({{"id",card}});
        add(row,"hand",1,source.kind?basic:card,source.up);
        const bool lost=card=="pdrink_01-3-015";
        const Ids pool{8,7,6};
        for(int n:pool)add(row,lost?"lost":card==handHold?"hand":"deck",n,lost?alpha:basic);
        Position p(row);
        ++r.scenarios;
        Sweep sweep{e.id,e.search,low,high,pool};
        const bool complete=visitSelections(*p.core,source.kind,0,32,[]{return true;},
            [&](const Core&,const BindLog& log){sweep.observe(log);});
        r.expect(card+" action complete",complete,1);
        if(sweep.check(r,card)&&complete)++r.steps;
    }
}

// One target has no prompts. The other repeats a hand-to-hold action, so
// the second pool must be rebuilt after removing the first selected instance.
inline void nested(const Json& seed,const Eff& e,Result& r){
    if(r.id!="e_effect-exam_force_play_card_search-p_card_search-deck_grave-select-1_1")return;
    for(int n=0;n<=4;++n){
        auto row=emptyRow(seed);
        row["planType"]=4;
        add(row,"hand",1,neo);
        Ids hand;
        for(int i=0;i<n;++i){hand.push_back(i+2);add(row,"hand",i+2,basic);}
        add(row,"deck",8,basic);add(row,"deck",9,handHold);
        Position p(row);
        ++r.scenarios;
        const int hold=p.db.id("e_effect-exam_card_move-p_card_search-hand-hold-select-1_1");
        Answers expected{{8}},actual;
        if(hand.empty())expected.insert(Ids{9});
        for(int a:hand){
            if(n==1)expected.insert(Ids{9,a});
            for(int b:hand)if(b!=a)expected.insert(Ids{9,a,b});
        }
        bool valid=true;
        const bool complete=visitSelections(*p.core,0,0,64,[]{return true;},[&](const Core& child,const BindLog& log){
            auto left=hand;
            Ids path;
            for(int i=0;i<log.n_selects;++i){
                const auto& group=log.selects[i];
                if(group.effect!=(i?hold:e.id)||group.n_picked!=1||group.picked[0].g||
                   instances(group.cand,group.n_cand)!=(i?left:Ids{8,9})){valid=false;return;}
                const int target=group.picked[0].n;
                if(i)std::erase(left,target);
                path.push_back(target);
            }
            Ids held;
            for(int j=0;j<zlen(&child,Z_HOLD);++j)held.push_back(child.g.cards[zget(&child,Z_HOLD,j)].number.n);
            if(path.empty()||held!=Ids(path.begin()+1,path.end())||!actual.insert(path).second)valid=false;
        });
        const auto label="nested hand "+to_string(n);
        r.expect(label+" complete",complete,1);
        r.expect(label+" rebuilt pools and held instances",valid,1);
        r.expect(label+" all legal paths",actual==expected,1);
        if(valid&&complete&&actual==expected){++r.steps;r.nested+=int(actual.size());}
    }
}
} // namespace PickCoverage

inline Json CheckPickCoverage(const Json& data,Json& tests){
    const auto start=tests.size();
    const auto& seed=data.at("tops").at(1);
    Position base(seed);
    const auto& master=*base.core->M;
    std::map<string,const Eff*> manual;
    for(int i=0;i<master.n_effects;++i){
        const auto& e=master.effects[i];
        if(e.pick_range_type==1)manual.emplace(base.db.label(e.id),&e);
    }
    std::map<string,const Json*> searches;
    for(const auto& search:data.at("searchMaster"))searches.emplace(str(search,"id"),&search);
    Json records=Json::array();
    int scenarios=0;
    for(const auto& raw:data.at("manualEffects")){
        PickCoverage::Result r{str(raw,"id"),tests,scenarios};
        const auto sid=str(raw,"produceCardSearchId");
        const int low=int(num(raw,"pickCountMin")),high=int(num(raw,"pickCountMax"));
        if(str(raw,"pickRangeType2")=="ProducePickRangeType_Select")r.unsupported="第二个手选槽尚无独立样例。";
        else if(!manual.contains(r.id)||!searches.contains(sid))r.unsupported="原表与编译表缺少对应手选或检索记录。";
        else if(low<0||high<=0||low>high||high>GKMS_MAX_SMALL)r.unsupported="选牌数量超出测试范围。";
        else try{
            const auto& e=*manual.at(r.id);
            r.expect("search id",e.search,base.db.id(sid));
            r.expect("minimum",int(e.has_pick_min?e.pick_min:0),low);
            r.expect("maximum",int(e.has_pick_max?e.pick_max:0),high);
            const auto type=str(raw,"effectType");
            const bool force=type=="ProduceExamEffectType_ExamForcePlayCardSearch"||
                             type=="ProduceExamEffectType_ExamForcePlayCardSearchWithCost";
            PickCoverage::direct(seed,*searches.at(sid),e,low,high,force,r);
            PickCoverage::actions(seed,e,low,high,r);
            PickCoverage::nested(seed,e,r);
        }catch(const std::exception& error){r.unsupported=error.what();}
        records.push_back(r.record());
    }
    return {{"scenarios",scenarios},{"assertions",tests.size()-start},{"records",std::move(records)}};
}
} // namespace ExamMobile
