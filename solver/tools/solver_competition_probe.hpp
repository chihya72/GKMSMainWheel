#pragma once
namespace ExamMobile {
inline Json CheckCompetition(const Json& data,Json& tests){
    const auto before=tests.size();
    int scenarios=0;
    auto expect=[&](const string& name,const Json& actual,const Json& expected){
        tests.push_back({{"case","Competition "+name},{"ok",actual==expected},
                         {"actual",actual},{"expected",expected}});
    };
    // A 12-turn competition with deliberately unequal allocations and
    // one additional turn. The final idol owns all extensions.
    auto base=data.at("tops").at(1);
    for(const auto* key:{"settingId","refineMissions","refineSectionNumber","auditionNpcDataList"})
        base.erase(key);
    base.update(Json{{"mode","Competition"},{"exam_type",9},{"turn",6},{"limitTurn",12},
        {"extraTurn",1},{"judgeParameter",150},{"competitionIdolCount",3},
        {"competitionSectionIndex",1},{"competitionSectionScores",{100,50}},
        {"competitionSectionByTurn",{0,0,0,1,1,1,1,2,2,2,2,2,2}},
        {"turnTargetStatusParameterTypeList",std::vector<int>(14,1)},
        {"currentParameterType",1},{"vocalBonusPermil",1000},{"currentTurnTotalConsumeStamina",0}});
    auto extend=[&](Position& p){
        auto* c=p.core.get();
        auto* effect=eff_ptr(c,p.db.id("e_effect-exam_extra_turn"));
        if(!effect)throw Error("missing extra turn effect");
        apply_effect(c,effect,1000);
        if(c->unsup)throw Error("unsupported extra turn");
    };
    auto skip=[&](Position& p){
        auto* c=p.core.get();
        if(session_step(c,2,0)||c->unsup)throw Error("competition skip failed");
    };
    {
        ++scenarios;
        Position p(base);
        auto& g=p.core->g;
        expect("middle starts",p.competition.start,4);
        expect("middle ends",p.rd.limit_turn,7);
        expect("global turn count",g.st.limit_turn+g.st.extra_turns,13);
        expect("section remaining",rt_left(p.core.get()),2);
        extend(p);
        expect("extra preserves global predicates",g.st.limit_turn+g.st.extra_turns,14);
        expect("extra does not postpone change",rt_left(p.core.get()),2);
        skip(p);
        expect("still this idol",g.s_finished,0);
        skip(p);
        expect("stop before change",g.s_finished,1);
        expect("no next deal",g.s_turn,7);
        Json result={{"score",182},{"targetVerified",true},{"targetMet",true},{"scoreMet",true}};
        p.annotateCompetition(result);
        expect("scope",result.at("scoreScope"),"section");
        expect("new score only",result["competition"]["projectedGain"],32);
        expect("section score only",result["competition"]["sectionScore"],82);
        expect("cumulative through section",result["competition"]["projectedTotal"],182);
        expect("partial result",result.at("incomplete"),true);
        expect("not verified",result.at("targetVerified"),false);
        expect("no complete target",result.at("targetMet"),false);
    }
    {
        ++scenarios;
        auto row=base;
        row.update(Json{{"turn",12},{"competitionSectionIndex",2},{"competitionSectionScores",{100,40,10}}});
        Position p(row);
        expect("last idol starts",p.competition.start,8);
        expect("last idol can finish",p.competition.partial,false);
        expect("last idol remaining",rt_left(p.core.get()),2);
        extend(p);
        expect("last idol gains extra",rt_left(p.core.get()),3);
        skip(p);skip(p);skip(p);
        expect("last idol finishes",p.core->g.s_finished,1);
        expect("last idol ending turn",p.core->g.s_turn,14);
        Json result={{"score",182},{"targetVerified",true}};
        p.annotateCompetition(result);
        expect("whole exam scope",result.at("scoreScope"),"exam");
        expect("last idol contribution",result["competition"]["sectionScore"],42);
        expect("keeps verification",result.at("targetVerified"),true);
    }
    for(const auto* key:{"competitionIdolCount","competitionSectionIndex","competitionSectionByTurn"}){
        ++scenarios;
        auto row=base;
        row.erase(key);
        Position p(row);
        expect(string("missing ")+key+" stops here",rt_left(p.core.get()),1);
        expect(string("missing ")+key+" unknown boundary",p.competition.known,false);
        skip(p);
        expect(string("missing ")+key+" no false continuation",p.core->g.s_finished,1);
    }
    {
        ++scenarios;
        auto row=base;
        row["competitionSectionIndex"]=2;
        Position p(row);
        expect("stale section cannot jump to final",p.competition.known,false);
        expect("stale section current turn only",p.rd.limit_turn,6);
    }
    {
        ++scenarios;
        auto row=base;
        row["competitionSectionScores"]={100,150};
        Position p(row);
        Json out={{"score",182}};
        p.annotateCompetition(out);
        expect("missing previous score log",out["competition"]["sectionScore"],nullptr);
        expect("remaining gain still available",out["competition"]["projectedGain"],32);
    }
    {
        ++scenarios;
        auto row=base;
        row.update(Json{{"competitionIdolCount",2},{"competitionSectionIndex",0},
                         {"competitionSectionByTurn",{0,0,0,0,0,0,1,1,1,1,1,1,1}}});
        row.erase("competitionSectionScores");
        Position p(row);
        expect("locked middle section",p.rd.limit_turn,6);
        Json out={{"score",182}};
        p.annotateCompetition(out);
        expect("opening contribution",out["competition"]["sectionScore"],182);
        struct Settings {
            int goal=goalMode.load(),manual=manualTarget.load();
            bool extend=continuous.load();
            ~Settings(){goalMode=goal;manualTarget=manual;continuous=extend;}
        } restore;
        goalMode=1;manualTarget=100;continuous=false;
        row["game"]=31009;
        bool claimed=false;
        Solve(row,1,false,100,[]{return true;},[&](Json v){
            if(flag(v,"targetMet")||flag(v,"targetVerified")||str(v,"stopReason")=="target")claimed=true;
            out=std::move(v);
        });
        expect("search completes",str(out,"state"),"done");
        expect("search scope",str(out,"scoreScope"),"section");
        expect("search marks incomplete",flag(out,"incomplete"),true);
        expect("no premature success",claimed,false);
    }
    {
        ++scenarios;
        Position p(data.at("tops").at(1));
        expect("ordinary forecast unchanged",p.competition.active,false);
        expect("no competition warning",p.competitionNote().empty(),true);
    }
    return {{"scenarios",scenarios},{"assertions",tests.size()-before}};
}
}
