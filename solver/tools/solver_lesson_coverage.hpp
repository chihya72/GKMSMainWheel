#pragma once
#include <array>
#include <map>

namespace ExamMobile {
inline Json CheckLessonCoverage(const Json& data,Json& tests){
    const auto before=tests.size();
    const auto& levels=data.at("config").at("lessonLevels");
    auto base=data.at("tops").at(0);
    // Two unupgraded common cards. Card 1 gains 9 at a cost of 4, card 2
    // gains 2 at a cost of 3. Both reach perfect from one point below it.
    base.update(Json{{"mode","Lesson"},{"settingId","p_exam_setting-1"},
        {"stamina",30},{"maxStamina",30},{"block",0},{"hasLimit",true},
        {"hand",{1,2}},{"deck",Json::array()},{"turnTargetStatusParameterTypeList",{1}}});
    base["currentTurnHandCardList"]=Json::array();
    base["cards"]=Json::object();
    for(int i=1;i<=2;++i){
        const auto id="p_card-00-act-0_00"+to_string(i);
        base["cards"][to_string(i)]={{"id",id},{"up",0}};
        base["currentTurnHandCardList"].push_back({{"id",id},{"upgradeCount",0}});
    }
    struct RestoreSettings {
        int goal=goalMode.load(),target=manualTarget.load();
        bool extend=continuous.load();
        ~RestoreSettings(){goalMode=goal;manualTarget=target;continuous=extend;}
    } restore;
    goalMode=1;
    continuous=false;
    std::map<std::array<int64_t,3>,Json> targets;
    int scenarios=0;
    Json records=Json::array();
    for(const auto& level:levels){
        const auto id=str(level,"id");
        const auto turn=num(level,"limitTurn"),success=num(level,"successThreshold");
        const auto cap=num(level,"resultTargetValueLimit");
        bool positive=false,negative=false,boundary=false;
        string status="failed",detail;
        auto expect=[&](const string& name,const Json& actual,const Json& expected){
            const bool ok=actual==expected;
            tests.push_back({{"case","Lesson "+id+" "+name},{"id",id},{"ok",ok},
                             {"actual",actual},{"expected",expected}});
            if(!ok&&detail.empty())detail=name;
            return ok;
        };
        try{
            if(id.empty()||turn<2||success<3||cap<=success+1||cap>=Tops::maxScore){
                status="unsupported";
                expect("two-point boundary fixture",false,true);
            }else{
                auto row=base;
                row.update(Json{{"turn",turn},{"limitTurn",turn},{"clearBorder",success},{"limitBorder",cap}});
                // Use the real turn settlement. On ordinary courses the
                // perfect bonus restores 2 HP per remaining turn, inclusive.
                auto play=[&](const string& name,int64_t start,int64_t score,const char* label,
                              bool cleared,int hp,int64_t target){
                    ++scenarios;
                    row["judgeParameter"]=start;
                    Position p(row);
                    auto c=p.core.get();
                    const int rc=session_step(c,0,1);
                    const auto& st=c->g.st;
                    return expect(name,Json{{"step",rc},{"finished",bool(c->g.s_finished)},
                        {"cleared",bool(c->g.s_cleared)},{"score",st.score},{"hp",st.stamina},
                        {"target",p.tops.mode.target()},{"label",p.tops.mode.label(st.score)}},
                        Json{{"step",0},{"finished",true},{"cleared",cleared},{"score",score},
                             {"hp",hp},{"target",target},{"label",label}});
                };
                const bool miss=play("success -1",success-3,success-1,"未达成功线",false,27,cap);
                const bool pass=play("success",success-2,success,"预计成功",false,27,cap);
                const bool above=play("success +1",success-1,success+1,"预计成功",false,27,cap);
                const bool shortfall=play("perfect -1",cap-3,cap-1,"预计成功",false,27,cap);
                const bool exact=play("perfect",cap-2,cap,"预计完美",true,29,cap);
                const bool excess=play("perfect +1",cap-1,cap,"预计完美",true,29,cap);

                // Only the manual target flag and the recommended card require
                // Solve. Identical level parameters give identical snapshots.
                const std::array<int64_t,3> key{turn,success,cap};
                if(!targets.count(key)){
                    ++scenarios;
                    manualTarget=int(cap+1);
                    Json result;
                    Solve(row,1,false,cap+1,[]{return true;},[&](Json r){result=std::move(r);});
                    targets[key]={{"state",str(result,"state")},{"target",num(result,"effectiveTarget")},
                        {"above",flag(result,"targetAboveLimit")},{"met",result.at("targetMet")},
                        {"score",num(result,"score")},{"hp",num(result,"hp")},{"card",num(result,"firstCard")}};
                }
                const bool unreachable=expect("manual target above perfect",targets.at(key),
                    Json{{"state","done"},{"target",cap+1},{"above",true},{"met",false},
                         {"score",cap},{"hp",29},{"card",2}});
                row["hasLimit"]=false;
                const bool uncapped=play("disabled cap",cap-1,cap+1,"预计成功",false,27,success);
                row["hasLimit"]=true;
                row["limitBorder"]=cap+1;
                const bool raised=play("raised cap",cap-2,cap,"预计成功",false,27,cap+1);
                row["turn"]=turn-1;
                const bool early=play("early perfect",cap-1,cap+1,"预计完美",true,30,cap+1);
                positive=pass&&above&&exact&&early;
                negative=miss&&shortfall&&unreachable&&uncapped;
                boundary=positive&&negative&&excess&&raised;
                if(boundary){
                    status="verified";
                    detail="末回合成功线 "+to_string(success)+"、完美线 "+to_string(cap)+
                        " 两侧，超限目标、同分体力、取消和提高上限、提前完美";
                }
            }
        }catch(const std::exception& e){
            expect("settlement exception",e.what(),"completed");
            detail=e.what();
        }
        records.push_back({{"id",id},{"status",status},{"positive",positive},{"negative",negative},
                           {"boundary",boundary},{"detail",detail}});
    }
    return {{"scenarios",scenarios},{"assertions",tests.size()-before},{"records",std::move(records)}};
}
} // namespace ExamMobile
