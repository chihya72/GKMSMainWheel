#pragma once
namespace ExamMobile {
inline Json CheckManualScenes(const Json& data,Json& tests){
    const auto before=tests.size();
    int scenarios=0,limits=0,stages=0;
    struct Settings {
        int goal=goalMode.load(),manual=manualTarget.load();
        bool extend=continuous.load();
        ~Settings(){goalMode=goal;manualTarget=manual;continuous=extend;}
    } restore;
    goalMode=1;manualTarget=0;continuous=false;
    auto expect=[&](const string& key,Json actual,Json expected){
        tests.push_back({{"case","Manual "+key},{"actual",actual},{"expected",expected},{"ok",actual==expected}});
    };
    auto seed=data.at("tops").at(0);
    seed.update(Json{{"turn",1},{"limitTurn",9},{"settingId","p_exam_setting-1"},
        {"stamina",30},{"maxStamina",50},{"block",0},{"hasLimit",true},{"limitBorder",900},
        {"judgeParameter",899},{"clearBorder",3},{"currentParameterType",1},{"turnCardPlayCount",0},
        {"hand",{1}},{"deck",{2,3,4}},{"turnTargetStatusParameterTypeList",std::vector<int>(9,1)},
        {"vocalBonusPermil",1000},{"danceBonusPermil",1000},{"visualBonusPermil",1000},
        {"currentTurnHandCardList",Json::array({Json{{"id","p_card-00-act-0_001"},{"upgradeCount",0}}})}});
    seed["cards"]=Json::object();
    for(int i=1;i<=4;++i)seed["cards"][to_string(i)]={{"id","p_card-00-act-0_001"},{"up",0}};
    auto solve=[&](Json row){
        Json out;
        row["game"]=100000+scenarios;
        Solve(row,1,false,0,[]{return true;},[&](Json v){out=std::move(v);});
        return out;
    };
    // One native action per master entry. The input is intentionally fixed
    // at one point below each positive limit to isolate the clipping rule.
    for(const auto& item:data.at("manualScenes")){
        ++scenarios;
        Json row=seed;
        auto mode=str(item,"mode");
        auto bound=num(item,"forceEndScore"),turns=num(item,"turn");
        auto step=str(item,"stepType");
        const int rank=int(num(item,"rankThreshold"));
        row.update({{"mode",mode},{"stepType",step.ends_with("Mid2")?17:step.ends_with("Final")?18:16},
            {"hasLimit",bound>0},{"limitBorder",bound>0?bound:-1},{"limitTurn",turns},
            {"judgeParameter",bound>0?bound-1:0},{"clearBorder",rank}});
        if(turns<=1||turns>32)throw Error("Unsupported turn schedule");
        row["turnTargetStatusParameterTypeList"]=std::vector<int>(size_t(turns),1);
        if(mode=="AuditionRefine"){
            row["settingId"]="p_exam_setting-refine_global";row["refineSectionNumber"]=1;
        }
        const int rivals=int(num(item,"npcCount"));
        row["isStaticNpcScore"]=true;
        row["auditionNpcDataList"]=Json::array();
        for(int j=0;j<rivals;++j)row["auditionNpcDataList"].push_back({{"currentScore",100+100*j}});
        Position pos(row);auto* c=pos.core.get();
        const int rc=session_step(c,0,0);
        const auto& rules=pos.tops.mode;
        const int64_t line=rank>rivals?0:(rivals-rank+1)*100;
        const bool passed=rc==0&&c->g.st.score==(bound>0?bound:9)&&bool(c->g.s_finished)==(bound>0)&&
            rules.target()==line&&(!line||rules.placement(line)==rank)&&(!bound||c->g.st.stamina==26);
        if(bound>0)++limits;
        if(passed)++stages;
        else expect(str(item,"sourceTable")+" row "+to_string(num(item,"sourceIndex")),
            Json::array({rc,c->g.st.score,bool(c->g.s_finished),rules.target(),c->g.st.stamina}),
            Json::array({0,bound>0?bound:9,bound>0,line,26}));
    }
    expect("all scene rows",stages,data.at("manualScenes").size());
    expect("nonempty manual scenes",stages>0,true);
    for(string mode:{"Lesson","Seminar","Audition","SeminarAudition","TourManual","LessonRefine"}){
        ++scenarios;
        Json row=seed;row["mode"]=mode;
        const bool course=mode=="Lesson"||mode=="Seminar"||mode=="LessonRefine";
        if(course){
            row["clearBorder"]=600;row["stepType"]=1;
            row["vocalBonusPermil"]=row["danceBonusPermil"]=row["visualBonusPermil"]=0;
        }
        if(mode=="LessonRefine")row["settingId"]="p_exam_setting-refine_global";
        Position pos(row);auto* c=pos.core.get();
        expect(mode+" legal",session_step(c,0,0),0);
        expect(mode+" clipped",c->g.st.score,900);
        expect(mode+" clipped split",c->g.st.score_vocal,course?0:1);
        expect(mode+" stamina",c->g.st.stamina,course&&mode!="LessonRefine"?44:26);
        expect(mode+" warnings",pos.warnings.empty(),true);
    }
    ++scenarios;
    auto row=seed;
    row.update({{"mode","Audition"},{"hasLimit",false},{"limitBorder",-1},{"turn",9},
        {"isStaticNpcScore",true},{"auditionNpcDataList",Json::array({Json{{"currentScore",900}},
        Json{{"currentScore",1300}},Json{{"currentScore",300}},Json{{"currentScore",1100}}})}});
    for(int rank:{1,2,3,5}){
        ++scenarios;
        row["clearBorder"]=rank;
        const int line=rank==1?1300:rank==2?1100:rank==3?900:0;
        auto v=solve(row);
        expect("rank "+to_string(rank)+" objective",num(v,"effectiveTarget"),line);
        expect("rank "+to_string(rank)+" pass",flag(v,"targetMet"),rank>=3);
        expect("rank "+to_string(rank)+" guaranteed",flag(v,"guaranteedRank"),rank==5);
    }
    row["isStaticNpcScore"]=false;
    row["clearBorder"]=2;
    expect("unknown rival",Tops(row).target(),0);
    for(auto& npc:row["auditionNpcDataList"]){npc["scoreMin"]=0;npc["scoreMax"]=num(npc,"currentScore")+100;}
    expect("upper estimate",Tops(row).target(),1200);
    expect("estimate flagged",Tops(row).estimated,true);
    ++scenarios;
    row["mode"]="TourManual";
    row["tourGrades"]=Json::array({Json{{"threshold",1200},{"grade",13}},Json{{"threshold",900},{"grade",12}},
                                   Json{{"threshold",0},{"grade",1}}});
    expect("tour target",Tops(row).target(),1200);
    expect("tour exact grade",Tops(row).tourGrade(900),"SS");
    expect("tour below grade",Tops(row).tourGrade(899),"F");
    row["hasLimit"]=true;row["limitBorder"]=1100;
    expect("highest attainable grade",Tops(row).target(),900);
    row["tourGrades"]=nullptr;
    expect("tour missing scale",Tops(row).tourGrade(901),"");
    expect("tour fallback",Tops(row).target(),1100);
    ++scenarios;
    row=seed;row.update({{"mode","Lesson"},{"tutorialRestricted",true},{"tutorialHandIndex",0}});
    const auto restricted=solve(row);
    expect("script controls action",str(restricted,"state"),"tutorial");
    expect("no conflicting advice",restricted.contains("next"),false);
    for(string mode:{"Contest","TourAuto","Angya","Audition"}){
        row.update({{"mode",mode},{"tutorialRestricted",false},{"replay",mode=="Audition"}});
        bool blocked=false;
        try{solve(row);}catch(const Error&){blocked=true;}
        expect(mode+" excluded",blocked,true);
    }
    return {{"scenarios",scenarios},{"assertions",tests.size()-before},{"testedRows",stages},{"cappedRows",limits}};
}
}
