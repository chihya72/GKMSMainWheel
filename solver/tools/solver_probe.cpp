// Offline only. Use the plugin loader and its full-route replay, never Unity.
#include <fstream>
#include <iostream>
// Historical release comparisons retain the old objectives only here.
#define GKMS_COMPARE_OLD_OBJECTIVES 1
#include "probe_engine.inc"
#ifndef SOLVER_RELEASE_REPLAY
#include "solver_effect_probe.hpp"
#include "solver_tops_probe.hpp"
#include "solver_encore_probe.hpp"
#include "solver_mission_probe.hpp"
#include "solver_forced_probe.hpp"
#include "solver_timer_probe.hpp"
#include "solver_generation_probe.hpp"
#include "solver_latte_probe.hpp"
#include "solver_equivalence_probe.hpp"
#include "solver_redirect_probe.hpp"
#include "solver_cost_probe.hpp"
#include "solver_debuff_probe.hpp"
#include "solver_copy_progress_probe.hpp"
#include "solver_focus_probe.hpp"
#include "solver_once_probe.hpp"
#include "solver_transition_probe.hpp"
#include "solver_selection_budget_probe.hpp"
#include "solver_trigger_coverage.hpp"
#include "solver_enchant_coverage.hpp"
#include "solver_gimmick_coverage.hpp"
#include "solver_pick_coverage.hpp"
#include "solver_restore_coverage.hpp"
#include "solver_search_coverage.hpp"
#include "solver_lesson_coverage.hpp"
#include "solver_goal_gap_probe.hpp"
#include "solver_opening_probe.hpp"
#include "solver_pool_filter_probe.hpp"
#include "solver_state_probe.hpp"
#include "solver_competition_probe.hpp"
#include "solver_manual_scenes_probe.hpp"
#ifdef GKMS_PLUGIN_CHECKS
#include "solver_plugin_probes.hpp"
#endif
#endif

int main(int argc,char** argv) {
    using namespace ExamMobile;
    bool audit=argc==3&&string(argv[2])=="--effects";
    if(!audit&&argc!=2)return 2;
    std::ifstream input(argv[1],std::ios::binary);
    string payload((std::istreambuf_iterator<char>(input)),{}), error;
    if(!InspectPack(payload,true,error)){
        std::cerr<<error<<'\n';
        return 1;
    }
    if(audit){
#ifdef SOLVER_RELEASE_REPLAY
        return 2;
#else
        try{
            Json data;std::cin>>data;
            const auto& rows=data.at("rows");
            Json result;
            int scenario=0;
            for(const auto& row:rows){
                EffectProbe probe(row);
                if(!scenario)result["tests"]=probe.regression();
                result["runs"].push_back(probe.scan(scenario++));
            }
            result["tops"]=CheckTops(data,result.at("tests"));
            result["encore"]=CheckEncore(data,result.at("tests"));
            result["special"]=CheckSpecialMissions(data,result.at("tests"));
            result["forced"]=CheckForced(data,result.at("tests"));
            result["timers"]=CheckTimers(data,result.at("tests"));
            result["generation"]=CheckGeneration(data,result.at("tests"));
            result["latte"]=CheckLatte(data,result.at("tests"));
            result["equivalent"]=CheckEquivalence(data,result.at("tests"));
            // Keep each assertion in the main verdict, with its origin even
            // when two probes use the same scenario or card name.
            auto section=[&](const char* name,Json (*check)(const Json&,Json&)){
                auto& tests=result.at("tests");
                const auto start=tests.size();
                try{
                    result["sections"][name]=check(data,tests);
                }catch(const std::exception& e){
                    tests.push_back({{"case",name},{"error",e.what()},{"ok",false}});
                    result["sections"][name]={{"assertions",tests.size()-start},{"scenarios",0}};
                }
                for(auto i=start;i<tests.size();++i)tests[i]["section"]=name;
            };
            section("redirect",CheckRedirect);
            section("costs",CheckCosts);
            section("debuffs",CheckDebuffs);
            section("copy_progress",CheckCopyProgress);
            section("focus",CheckFocus);
            section("once",CheckOnce);
            section("transitions",CheckTransitions);
            section("selection_budget",CheckSelectionBudget);
            section("trigger_coverage",CheckTriggerCoverage);
            section("enchant_coverage",CheckEnchantCoverage);
            section("gimmick_coverage",CheckGimmickCoverage);
            section("pick_coverage",CheckPickCoverage);
            section("restore_coverage",CheckRestoreCoverage);
            section("search_coverage",CheckSearchCoverage);
            section("lesson_coverage",CheckLessonCoverage);
            section("goal_gap",CheckGoalGap);
            section("pool_filters",CheckPoolFilters);
            section("state_evidence",CheckStateEvidence);
            section("competition",CheckCompetition);
            section("manual_scenes",CheckManualScenes);
#ifdef GKMS_PLUGIN_CHECKS
            pluginChecks(section);
#endif
            std::cout<<result.dump()<<'\n';
            return 0;
        }catch(const std::exception& e){
            std::cerr<<e.what()<<'\n';
            return 1;
        }
#endif
    }
    for(string line;std::getline(std::cin,line);){
        auto row=Json::parse(line);
        int goal=int(num(row,"goalMode"));
        auto target=num(row,"target");
        try{
            if(flag(row,"alphaProbe")){
                Position pos(row);
                auto* c=pos.core.get();
                const int slot=new_card(c,pos.db.id("p_card-01-ref-1_099"),num(row,"alphaTier"));
                if(slot<0 || c->unsup)throw Error("cannot generate alpha");
                zappend(c,Z_HAND,slot);
                deck_end_turn(c);
                bool lost=false,redrawn=false;
                for(int i=0;i<zlen(c,Z_LOST);++i)lost|=zget(c,Z_LOST,i)==slot;
                const int count=zlen(c,Z_DECK)+zlen(c,Z_GRAVE);
                int16_t drawn[GKMS_MAX_CARDS];
                if(count<1||count>GKMS_MAX_CARDS||deck_draw(c,count,drawn)!=count||c->unsup)
                    throw Error("cannot redraw after turn end");
                for(int i=0;i<count;++i)redrawn|=drawn[i]==slot;
                std::cout<<Json{{"lost",lost},{"redrawn",redrawn}}.dump()<<'\n';
                continue;
            }
            if(goal<0||goal>2||(goal==1&&target<=0)||(goal!=1&&target!=0))throw Error("invalid replay objective");
#ifdef SOLVER_LEGACY_REPLAY
            if(goal)throw Error("legacy solver has no goal modes");
#else
            goalMode=goal;
            manualTarget=0;
#endif
            Json result;
            Solve(row,1,goal==2,target,[]{return true;},[&](Json value){result=std::move(value);});
            if(str(result,"state")!="done"||flag(result,"incomplete")||!result.at("warnings").empty()
               ||result.at("route").empty())throw Error("incomplete replay");
#ifndef SOLVER_LEGACY_REPLAY
            if(num(result,"effectiveTarget")!=target||flag(result,"targetMissing"))
                throw Error("solver did not use requested target");
#endif
            int stock=0;
            for(const auto& drink:field(row,"drinkList"))if(!drink.is_null())++stock;
            auto left=result.at("drinks").get<int>();
            if(goal==2&&left!=stock)throw Error("reserved drink consumed");
            Json replay{{"score",result.at("score")},{"hp",result.at("hp")},{"goalMode",goal},
                        {"drinks",left},{"drinkUsed",stock-left},{"effectiveTarget",target},
                        {"targetMet",flag(result,"targetMet")}};
            if(result.contains("tops"))replay["tops"]=result.at("tops");
            if(result.contains("mission"))replay["mission"]=result.at("mission");
            if(result.contains("priorityKey"))replay["priorityKey"]=result.at("priorityKey");
            std::cout<<replay.dump()<<'\n';
        }catch(const std::exception& e){
            std::cout<<Json{{"error",e.what()},{"goalMode",goal}}.dump()<<'\n';
        }
    }
}
