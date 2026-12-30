#pragma once
namespace ExamMobile {
// Missing mission metadata must not turn the user's "score and missions"
// objective into a score-only stop, even on the final action.
inline Json CheckGoalGap(const Json& data,Json& tests){
    const auto start=tests.size();
    struct Settings {
        int goal=goalMode.load(),manual=manualTarget.load();
        bool priority=prioritizeMissions.load(),extend=continuous.load();
        ~Settings(){goalMode=goal;manualTarget=manual;prioritizeMissions=priority;continuous=extend;}
    } restore;
    int scenarios=0;
    auto expect=[&](const string& label,int64_t actual,int64_t expected){
        tests.push_back({{"case","Goal gap "+label},{"actual",actual},
                         {"expected",expected},{"ok",actual==expected}});
    };
    const auto& lesson=data.at("tops").at(0);
    auto verify=[&](string name,Json row,int manual,bool priority,bool unknown,bool full){
        ++scenarios;
        row["game"]=11000+scenarios;
        goalMode=1;manualTarget=manual;prioritizeMissions=priority;continuous=false;
        Json out;bool premature=false;
        Solve(row,1,false,manual?manual:100,[]{return true;},[&](Json v){
            if(!full&&flag(v,"targetMet"))premature=true;
            out=std::move(v);
        });
        expect(name+" done",str(out,"state")=="done",1);
        expect(name+" score met",flag(out,"scoreMet"),1);
        expect(name+" combined objective",flag(out,"targetMet"),full);
        expect(name+" premature interim result",premature,0);
        if(!full)expect(name+" target stop",str(out,"stopReason")=="target",0);
        if(unknown){
            expect(name+" has task preview",out.contains("mission"),1);
            expect(name+" pending",flag(field(out,"mission"),"known"),0);
            expect(name+" complete",flag(field(out,"mission"),"complete"),0);
        }
    };
    Json tower=lesson;
    tower.update({{"mode","Tower"},{"settingId","p_exam_setting-1"},{"clearBorder",3},
        {"hasLimit",false},{"limitBorder",-1},{"judgeParameter",100},{"isStaticNpcScore",true},
        {"auditionNpcDataList",Json::array({Json{{"currentScore",100}},Json{{"currentScore",75}}})}});
    tower["towerRanks"]=Json::array();
    for(int n=1;n<=3;++n)tower["towerRanks"].push_back({{"rank",n},{"examBattleRank",4-n},{"triggers",Json::array()}});
    const auto id="e_trigger-exam_end_turn-debuff_count_up-2-remaining_turn-1-for_tower_stage26";
    tower["towerRanks"][2]["triggers"].push_back({{"id",id},{"count",1},{"achieveCount",0}});
    verify("known incomplete",tower,100,true,false,false);
    tower["towerRanks"][2]["triggers"][0].erase("achieveCount");
    verify("tower progress missing",tower,100,true,true,false);
    verify("tower automatic",tower,0,true,true,false);
    verify("tower score only",tower,100,false,true,true);
    tower["towerRanks"]=nullptr;
    tower["solverErrors"]={{"towerRanks","unavailable"}};
    verify("tower unavailable",tower,100,true,true,false);
    auto missing=lesson;
    missing["refineMissions"]=nullptr;
    missing["solverErrors"]={{"refineMissions","unavailable"}};
    verify("refine missing list",missing,8,true,true,false);
    verify("refine automatic",missing,0,true,true,false);
    verify("refine score only",missing,8,false,true,true);
    verify("refine without tasks",lesson,8,true,false,true);
    // Use raw observations, not a pre-filled Core. SP is a property of
    // the lesson itself. Clearing a hard lesson only relaxes color filters.
    for(int step:{1,2,3,5,8,22,30,32,34,42}){
        ++scenarios;
        auto row=lesson;
        row.update({{"mode","Lesson"},{"stepType",step},{"clearBorder",8},{"judgeParameter",8}});
        Position sample(row);
        auto* engine=sample.core.get();
        const auto* sp=trig_row(engine,sample.db.id("e_trigger-exam_start_turn-lesson_sp"));
        if(!sp)throw Error("missing SP lesson trigger");
        const bool expected=step==2||step==5||step==8||step==30||step==32||step==34;
        expect("SP step "+to_string(step),trigger_condition_matches(engine,sp,nullptr,0,4,0),expected);
        if(step==3){
            expect("hard lesson cleared",matches_lesson_type(engine,6),1);
            --engine->g.st.score;
            expect("hard lesson below threshold",matches_lesson_type(engine,6),0);
        }
    }
    ++scenarios;
    Position p(lesson);Plan old;
    old.path={512,513,514,256};
    for(size_t i=0;i<old.path.size();++i)old.before.emplace_back(*p.core,false);
    auto next=old;
    expect("unchanged path",resumePickSearch(old,next,4),4);
    next.path[1]=512;
    expect("earlier replacement",resumePickSearch(old,next,4),1);
    next=old;next.before[1].picks={{-1,1},{9,0}};
    expect("same action different pick",resumePickSearch(old,next,4),2);
    next=old;next.path[0]=513;
    expect("new opening",resumePickSearch(old,next,4),1);
    next=old;next.path.push_back(512);next.before.emplace_back(*p.core,false);
    expect("longer route",resumePickSearch(old,next,4),4);
    return {{"assertions",tests.size()-start},{"scenarios",scenarios}};
}
} // namespace ExamMobile
