#pragma once
#include "solver_predicate_cases.hpp"

namespace ExamMobile {
namespace GimmickCoverage {
// The source YAML uses named enums. Check their wire values separately from
// both the position loader and the dispatcher's predicate implementation.
inline int fieldType(const string& key){
    static const std::map<string,int> values={
        {"Unknown",-1},{"ParameterBuff",1},{"StaminaUpMultiple",4},{"StaminaLessMultiple",5},
        {"StaminaConsumptionDown",9},{"ConcentrationUp",11},{"PreservationUp",12},
        {"PlayCardSkill",19},{"PlayCardLesson",20},{"ConditionThresholdMultiple",27},
        {"ConditionThresholdMultipleDown",28},{"LessonBuffUp",33},{"BlockUp",34},{"ReviewUp",35},
        {"ParameterBuffUp",38},{"CardPlayAggressiveUp",42},{"FullPowerPointGetSumUp",45},
        {"StanceChangeCountUp",47},{"ConcentrationChangeCountUp",48},{"PreservationChangeCountUp",49},
        {"FullPowerChangeCountUp",50},{"CardSearchCountUp",51},{"ParameterBuffMultiplePerTurnUp",53},
        {"DebuffCountUp",58}
    };
    const auto i=values.find(key.substr(key.find_last_of('_')+1));
    return i==values.end()?-2:i->second;
}

inline int addLost(Position& p,const char* id){
    auto c=p.core.get();
    const int pid=p.db.id(id);
    if(!card_row(c,pid,0))return -1;
    const int slot=new_card(c,pid,0);
    if(slot<0||c->unsup)return -1;
    zappend(c,Z_LOST,slot);
    return c->unsup?-1:slot;
}

inline bool arrange(Position& p,const GimmickRow& g,bool accept){
    if(g.field_status_type<0)return true;
    const bool neg=(g.field_status_check_type==1)!=(!accept);
    if(g.field_status_type!=51)
        return PrepareTriggerField(p,g.field_status_type,g.field_status_value,neg,g.field_status_search,0);
    // Five vs six SSR cards in Lost. Include a non-SSR in Lost and leave
    // SSRs in the hand so counting the whole zone or all SSRs is observable.
    if(p.db.label(g.field_status_search)!="p_card_search-ssr-lost"||g.field_status_value!=6||
       zlen(p.core.get(),Z_LOST)!=0||addLost(p,"p_card-00-act-0_001")<0)return false;
    static const char* const ssr[]={"p_card-01-act-3_010","p_card-01-act-3_029","p_card-01-act-3_030",
                                    "p_card-01-act-3_031","p_card-00-sup-3_125","p_card-00-men-3_003"};
    for(int i=0;i<6-int(neg);++i)if(addLost(p,ssr[i])<0)return false;
    return true;
}

struct Dispatcher {
    std::unique_ptr<BindLog> log=std::make_unique<BindLog>();
    std::array<BindTrace,256> trace{};
    int scenarios=0;
    // session_start_turn calls the pre-draw group before advancing the
    // deck/state counters. No indexing into the turn schedule is needed.
    static void clock(Position& p,int turn,int preDraw){
        auto& game=p.core->g;
        game.s_turn=turn;
        game.d_current_turn=game.st.turn=turn-preDraw;
        game.st._in_turn_start=!preDraw;
        p.rd.limit_turn=game.st.limit_turn=std::max<int64_t>(turn,game.st.limit_turn);
    }
    int run(Position& p,int turn,int preDraw){
        auto c=p.core.get();
        log->n_events=log->n_selects=log->overflow=0;
        log->trace_n=log->trace_overflow=log->trace_mode=0;
        log->trace=trace.data();log->trace_cap=int(trace.size());
        c->blog=log.get();
        ++scenarios;
        apply_gimmick_rows(c,turn,preDraw,preDraw?NONE:parameter_permil(c));
        c->blog=nullptr;
        if(c->unsup||log->overflow||log->trace_overflow)
            throw Error("dispatcher unsupported "+to_string(c->unsup)+"/"+to_string(c->unsup_info));
        if(!log->trace_n)return -1;
        const auto& first=trace.front();
        if(first.kind!=3||!first.indirect||first.turn!=turn-preDraw)return -2;
        return first.effect;
    }
};
} // namespace GimmickCoverage

inline Json CheckGimmickCoverage(const Json& data,Json& tests){
    using GimmickCoverage::Dispatcher;
    const auto start=tests.size();
    const auto& exam=data.at("tops").at(1);
    Position reference(exam);
    const auto& db=reference.db;
    std::map<string,std::vector<const Json*>> master;
    for(const auto& row:data.at("gimmickMaster"))master[str(row,"id")].push_back(&row);
    const auto preDraw=data.at("gimmickPreDraw").get<std::unordered_set<string>>();
    Json records=Json::array();
    Dispatcher dispatcher;
    auto baseline=std::make_unique<Core>();
    int conflicts=0,logicalOnly=0;
    for(auto group=db.stages.begin();group!=db.stages.end();++group){
        const string id=group.key();
        auto row=exam;
        row["gimmickGroupId"]=id;
        Position p(row);
        *baseline=*p.core;
        auto& src=master[id];
        std::stable_sort(src.begin(),src.end(),[](const Json* a,const Json* b){
            return std::pair{num(*a,"startTurn"),num(*a,"priority")}<
                   std::pair{num(*b,"startTurn"),num(*b,"priority")};
        });
        for(size_t index=0;index<group.value().size();++index){
            const int priority=group.value()[index][1].get<int>();
            bool positive=false,negative=false,boundary=false,failed=false;
            string status="unmatched",detail;
            auto expect=[&](const char* label,int actual,int expected){
                tests.push_back({{"case",string("gimmick ")+label},{"id",id},{"table","gimmicks"},
                                 {"priority",priority},{"actual",actual},{"expected",expected},{"ok",actual==expected}});
                if(actual!=expected){
                    failed=true;
                    if(detail.empty())detail=string(label)+" expected "+to_string(expected)+" got "+to_string(actual);
                }
                return actual==expected;
            };
            try{
                if(index>=src.size())throw Error("master row missing");
                const auto& source=*src[index];
                const auto effect=str(source,"produceExamEffectId");
                const auto search=str(source,"fieldStatusProduceCardSearchId");
                const auto check=str(source,"fieldStatusCheckType");
                const int type=GimmickCoverage::fieldType(str(source,"fieldStatusType"));
                if(type==-2||(check!="ProduceExamTriggerCheckType_Unknown"&&check!="ProduceExamTriggerCheckType_Not"))
                    throw Error("unknown source predicate");
                if(!expect("group size",p.rd.n_gimmick_rows,int(src.size()))||index>=p.effects.size())
                    throw Error("incomplete group");
                const auto& g=p.effects[index];
                const int expectedEffect=db.id(effect);
                if(expectedEffect<0||!eff_ptr(baseline.get(),expectedEffect)||(!search.empty()&&db.id(search)<0))
                    throw Error("effect or search missing");
                const bool same=g.priority==num(source,"priority")&&priority==g.priority&&
                    g.start_turn==num(source,"startTurn")&&g.field_status_type==type&&
                    g.field_status_value==num(source,"fieldStatusValue")&&
                    g.field_status_check_type==(check=="ProduceExamTriggerCheckType_Not"?1:-1)&&
                    g.field_status_search==db.id(search)&&g.is_positive==int(flag(source,"isPositive"))&&
                    g.effect==expectedEffect&&g.pre_draw==int(preDraw.count(effect));
                if(!expect("master row and priority",same,1))throw Error("source or ordering mismatch");

                // In this master a group has one row per turn. Never infer a
                // particular winner from an effect ID shared by competing rows.
                auto occupied=[&](int turn){
                    return std::count_if(p.effects.begin(),p.effects.end(),
                                         [&](const GimmickRow& other){return other.start_turn==turn;});
                };
                if(occupied(g.start_turn)!=1)throw Error("overlapping rows require a separate winner fixture");
                auto probe=[&](const char* label,int turn,int phase,bool accept,bool hit){
                    *p.core=*baseline;
                    Dispatcher::clock(p,turn,phase);
                    if(!GimmickCoverage::arrange(p,g,accept))throw Error("predicate fixture unavailable");
                    // All pre-draw entries here move cards from Lost back to the
                    // deck. Give the search a real 8-stamina active SSR to move.
                    const int lost=g.pre_draw?GimmickCoverage::addLost(p,"p_card-01-act-3_010"):-1;
                    if((g.pre_draw&&lost<0)||p.core->unsup)throw Error("invalid card fixture");
                    const int actual=dispatcher.run(p,turn,phase);
                    bool pass=expect(label,actual,hit?expectedEffect:-1);
                    if(lost>=0){
                        const int destination=hit?Z_DECK:Z_LOST;
                        pass=expect("card destination",zfind(p.core.get(),destination,lost)>=0,1)&&pass;
                    }
                    return pass;
                };
                positive=probe("eligible",g.start_turn,g.pre_draw,true,true);
                const bool phaseRejected=probe("opposite phase",g.start_turn,!g.pre_draw,true,false);
                if(type>=0)negative=probe("predicate rejected",g.start_turn,g.pre_draw,false,false);
                else{
                    // Unconditional rows have a timing boundary only. Use a
                    // vacant turn so a neighbouring effect cannot mask a miss.
                    int other=g.start_turn-1;
                    while(other>0&&occupied(other))--other;
                    if(!other){other=g.start_turn+1;while(occupied(other))++other;}
                    negative=probe("other turn",other,g.pre_draw,true,false);
                }
                boundary=positive&&negative&&phaseRejected;
                if(g.start_turn>32){
                    ++logicalOnly;
                    status="executed";
                    if(detail.empty())detail="logical turn "+to_string(g.start_turn)+" only, outside the 32-entry turn schedule";
                }else if(boundary){
                    status="verified";
                    detail=type<0?"turn and phase":"adjacent predicate cases and phase";
                }
            }catch(const std::exception& e){
                status="unsupported";
                if(detail.empty())detail=e.what();
            }
            if(failed)status="failed";
            records.push_back({{"id",id},{"priority",priority},{"status",status},{"positive",positive},
                               {"negative",negative},{"boundary",boundary},{"detail",detail}});
        }

        // A separate synthetic tie exercises first-eligible selection. Reuse
        // two real predicates and effects but never credit this to master rows.
        if(!conflicts&&p.effects.size()==3&&p.effects[1].field_status_type==34&&
           p.effects[1].field_status_check_type==1&&p.effects[2].field_status_type==42&&
           p.effects[2].field_status_check_type!=1&&p.effects[1].priority<p.effects[2].priority&&
           p.effects[1].effect!=p.effects[2].effect&&!p.effects[1].pre_draw&&!p.effects[2].pre_draw&&
           p.effects[0].start_turn!=p.effects[1].start_turn){
            const auto& first=p.effects[1];
            auto& second=p.effects[2];
            second.start_turn=first.start_turn;
            for(bool both:{true,false}){
                *p.core=*baseline;
                Dispatcher::clock(p,first.start_turn,0);
                p.core->g.st.block=first.field_status_value-int(both);
                p.core->g.st.aggressive=second.field_status_value;
                const int actual=dispatcher.run(p,first.start_turn,0);
                const int expected=both?first.effect:second.effect;
                tests.push_back({{"case",both?"synthetic gimmick priority":"synthetic gimmick fallback"},
                                 {"actual",actual},{"expected",expected},{"traces",dispatcher.log->trace_n},
                                 {"ok",actual==expected&&dispatcher.log->trace_n==1}});
                ++conflicts;
            }
        }
    }
    tests.push_back({{"case","gimmick source count"},{"actual",records.size()},
                     {"expected",data.at("gimmickMaster").size()},{"ok",records.size()==data.at("gimmickMaster").size()}});
    return {{"scenarios",dispatcher.scenarios},{"assertions",tests.size()-start},{"records",std::move(records)},
            {"syntheticPriorityCases",conflicts},{"logicalTurnOnly",logicalOnly}};
}
} // namespace ExamMobile
