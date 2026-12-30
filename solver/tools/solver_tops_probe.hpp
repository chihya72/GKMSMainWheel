#pragma once

// Exercise the real snapshot loader, legal actions, scoring and search. The
// public master describes trigger conditions, not a player's current missions.
namespace ExamMobile {
inline Json CheckTops(const Json& data,Json& tests){
    const auto& lesson=data.at("tops").at(0);
    const auto& exam=data.at("tops").at(1);
    const auto& cfg=data.at("config");
    auto before=tests.size();
    auto expect=[&](const string& name,int64_t actual,int64_t expected){
        tests.push_back({{"case","TOPS "+name},{"actual",actual},{"expected",expected},{"ok",actual==expected}});
    };
    auto check=[&](const string& name,auto fn){
        try{fn();}
        catch(const std::exception& e){tests.push_back({{"case","TOPS "+name},{"error",e.what()},{"ok",false}});}
    };
    auto solve=[](const Json& row,int goal,int manual=0){
        goalMode=goal;manualTarget=manual;
        Json r;
        Solve(row,1,false,0,[]{return true;},[&](Json x){r=std::move(x);});
        if(str(r,"state")!="done"||field(r,"route").empty())throw Error("incomplete TOPS replay");
        return r;
    };
    auto lookup=[&](const char* table,const string& id)->const Json&{
        for(auto& r:cfg.at(table))if(str(r,"id")==id)return r;
        throw Error(string(table)+" missing "+id);
    };
    int sections=0,actions=0,missions=0,split=0,customs=0;
    check("settings",[&]{
        const auto& settings=cfg.at("RefineSetting");
        expect("settings present",!settings.empty(),1);
        for(auto& r:settings){
            auto id=str(r,"examSettingID");
            const auto& setting=lookup("ExamSetting",id);
            Position pos(exam);
            expect(id+" recovery",pos.core->M->es_turn_end_recovery,setting.at("examTurnEndRecoveryStamina"));
            expect(id+" hold",pos.core->g.d_hold_limit,setting.at("holdLimit"));
            expect(id+" hand",pos.core->g.d_hand_limit,setting.at("handLimit"));
            expect(id+" draw",pos.core->g.d_turn_start_distribute,setting.at("turnStartDistribute"));
        }
        auto row=exam;row.erase("settingId");row["stamina"]=14;
        Position p(row);
        expect("missing setting skip",session_step(p.core.get(),2,0),0);
        expect("missing setting stamina",p.core->g.st.stamina,14);
        expect("missing setting notice",!p.warnings.empty(),1);
    });
    for(const auto& step:cfg.at("RefineStepAudition")){
        const string key=str(step,"id");
        check(key,[&]{
            auto& battle=lookup("ProduceExamBattleConfig",str(step,"produceExamBattleConfigId"));
            auto& npc=lookup("ProduceExamBattleNpcGroup",str(step,"produceExamBattleNpcGroupId"));
            const auto turns=num(battle,"turn");
            auto lo=num(npc,"scoreMin"),hi=num(npc,"scoreMax"),mid=(lo+hi)/2;
            expect(key+" rank",num(step,"rankThreshold"),1);
            if(turns<2||turns>32||lo<=0||hi<lo||hi>=Tops::maxScore)throw Error("unsupported turns or score range");
            auto row=exam;
            row["limitTurn"]=turns;
            auto& rival=row.at("auditionNpcDataList").at(0);
            rival["scoreMin"]=lo;rival["scoreMax"]=hi;
            rival["currentScore"]=0;
            rival["scoreList"]=std::vector<int64_t>(size_t(turns),0);
            rival["scoreList"].back()=mid;
            expect(key+" schedule",Tops(row).target(),mid);
            rival["currentScore"]=1;
            expect(key+" fallback",Tops(row).target(),hi);
            expect(key+" estimate",Tops(row).estimated,1);
            rival.erase("scoreMax");
            expect(key+" unknown",Tops(row).target(),0);
            ++sections;
        });
    }
    expect("last audition",sections,Tops::lastSection);
    check("non-refine lesson ceiling",[&]{
        auto row=lesson;
        const auto& level=cfg.at("lessonLevel");
        row["mode"]="Lesson";row["settingId"]="p_exam_setting-1";
        auto cap=num(level,"resultTargetValueLimit");
        row["turn"]=row["limitTurn"]=num(level,"limitTurn");
        row["clearBorder"]=num(level,"successThreshold");row["limitBorder"]=cap;
        row["turnTargetStatusParameterTypeList"]=Json::array({1});
        row["judgeParameter"]=cap-1;
        auto result=solve(row,1,int(cap+1));
        expect("ordinary capped",num(result,"score"),cap);
        expect("unreachable target",flag(result,"targetMet"),0);
        expect("unreachable target notice",flag(result,"targetAboveLimit"),1);
        expect("ordinary recover and conserve hp",num(result,"hp"),29);
    });
    check("refine-only removal",[&]{
        Position p(exam);
        int raw=0;
        for(int i=0;i<p.db.refine.n_cards;++i){
            raw+=p.db.refine.cards[i].end_turn_lost!=0;
        }
        expect("removed card levels",raw,cfg.at("endLost").size());
        for(const auto& card:cfg.at("endLost")){
            auto row=exam;
            auto id=card[0].get<string>();
            int up=card[1].get<int>();
            Position pos(row);
            auto c=pos.core.get();
            int slot=create_card_hand(c,pos.db.id(id),up);
            if(slot<0||c->unsup||zfind(c,Z_HAND,slot)<0)throw Error("failed to create "+id);
            deck_end_turn(c);
            expect(id+"/"+to_string(up)+" removed",zfind(c,Z_LOST,slot)>=0&&zfind(c,Z_GRAVE,slot)<0,1);
            row["mode"]="Lesson";row["settingId"]="p_exam_setting-1";
            Position ordinary(row);
            const auto* def=card_row(ordinary.core.get(),ordinary.db.id(id),up);
            expect(id+" no leakage",def?def->end_turn_lost:-1,0);
        }
    });
    check("incomplete snapshot",[&]{
        auto row=lesson;
        row.erase("limitBorder");
        Position p(row);
        expect("success threshold",p.tops.mode.target(),8);
        expect("missing perfect",p.tops.mode.perfect,0);
        expect("no artificial cap",p.core->g.st.has_score_limit,0);
        row=exam;
        row.erase("refineSectionNumber");
        TopsObjective objective(row);
        objective.configure(1,objective.mode.target(),false);
        expect("unknown section",objective.carry,0);
        row["refineSectionNumber"]=Tops::lastSection;
        expect("final audition",Tops(row).finalExam(),1);
    });
    check("opening coverage",[&]{
        Position p(exam);
        auto trial=std::make_unique<BatchResult>();
        trial->tops=&p.tops;trial->openingTurn=p.core->g.st.turn;
        auto route=std::make_unique<Completion>();
        const uint16_t legal[]{512,513,514,515,256};
        auto opening=[&]{return BatchResult::opening(trial.get(),route.get(),p.core.get(),legal,5,4);};
        for(int i=0;i<5;++i)expect("opening after failed rollout "+to_string(i),opening(),i);
        route->n=1;route->path[0]=515;
        trial->moves[515].visits=1;
        for(int i=0;i<4;++i)expect("alpha follow-up "+to_string(i),opening(),i);
    });
    for(int goal:{0,1,2})check("course",[&]{
        auto r=solve(lesson,goal);
        string name="course "+to_string(goal);
        expect(name+" cap",num(r,"score"),18);
        expect(name+" hp",num(r,"hp"),27);
        expect(name+" opening",num(r,"firstCard"),2);
        if(goal==1)expect(name+" automatic target",num(r,"effectiveTarget"),18);
    });
    check("manual",[&]{
        auto r=solve(exam,1,1234108001);
        expect("manual target",num(r,"effectiveTarget"),1234108001);
    });
    for(auto& card:cfg.at("cards"))for(auto row:{lesson,exam}){
        string name=str(row,"mode")+" "+card.at(0).get<string>()+"/"+card.at(1).dump();
        check(name,[&]{
            row["stamina"]=row["maxStamina"]=60;
            row["cards"]["1"].update(Json{{"id",card[0]},{"up",card[1]}});
            row["currentTurnHandCardList"][0].update(Json{{"id",card[0]},{"upgradeCount",card[1]}});
            Position p(row);
            expect(name,session_step(p.core.get(),0,0),0);
            ++actions;
        });
    }
    expect("exclusive cards present",actions>0,1);
    for(const auto& group:cfg.at("RefineProduceCardCustomizeGroup")){
        auto id=str(group,"produceCardId");
        check("customize "+id,[&]{
            auto row=exam;
            auto& card=row["cards"]["1"];
            auto& ids=group.at("produceCardCustomizeIds");
            card.update(Json{{"id",id},{"up",0},{"produceCardCustomizeIdList",ids},
                             {"customizeCountList",std::vector<int>(ids.size(),1)}});
            row["currentTurnHandCardList"][0]["id"]=id;
            Position p(row);
            auto c=p.core.get();
            int slot=zget(c,Z_HAND,0);
            for(auto& key:ids){
                auto index=p.db.id(key.get<string>());
                bool found=false;
                for(int i=0;i<c->M->n_custs;++i)
                    if(c->M->custs[i].id==index&&c->M->custs[i].count==1){found=true;break;}
                if(!found)throw Error("unknown customization "+key.dump());
                ++customs;
            }
            // Some cards have a play condition. Resolve their customized
            // attributes without treating an unmet condition as a legal play.
            can_play(c,slot);
            expect("customize "+id,!c->unsup&&c->g.cards[slot].n_customizes==int(ids.size()),1);
        });
    }
    expect("customizations present",customs>0,1);
    check("alpha",[&]{
        for(bool light:{false,true}){
            auto row=exam;
            if(light)row["statusList"].push_back({{"class","TriggerEffectStatusEffect"},
                {"triggerItemId","pitem_01-0-017-refine"},{"statusEnchantId","enchant-p_item_effect_01-0-017-refine-enc01"},
                {"limitCountInTurn",1},{"limitCountInTurnRemain",1}});
            Position p(row);
            auto c=p.core.get();
            string name=light?"alpha + purple light ":"alpha ";
            expect(name+"play",session_step(c,0,3),0);
            expect(name+"turn",c->g.st.turn,2);
            expect(name+"focus",c->g.st.lesson_buff,light?3:1);
            expect(name+"draw",zlen(c,Z_HAND),4);
            expect(name+"drawn card",c->g.cards[zget(c,Z_HAND,3)].number.n,5);
            expect(name+"follow-up",session_step(c,0,0),0);
        }
        // A possible state matching a reported 277-point alpha. Neither
        // the hidden focus nor the two drinks are inferred from the image.
        auto combo=exam;
        combo["cards"]["4"]["affectGrowEffectIdList"]={"g_effect-cost_reduce-2"};
        combo["statusList"].push_back({{"class","LessonBuffStatusEffect"},{"value",64}});
        combo["drinkList"]=Json::array({Json{{"id","pdrink_00-1-001"}},Json{{"id","pdrink_00-1-004"}}});
        Position chain(combo);
        auto c=chain.core.get();
        expect("alpha reduced cost",session_step(c,0,3),0);
        expect("alpha score at 425 percent",c->g.st.score,277);
        expect("alpha draws stimulus",chain.db.label(c->g.cards[zget(c,Z_HAND,3)].produce_card_id)=="p_card-01-men-2_098",1);
        expect("alpha plays stimulus",session_step(c,0,3),0);
        expect("stimulus continues",c->g.st.turn,2);
        auto result=solve(combo,2);
        expect("keep both drinks",num(result,"drinks"),2);
        bool seen=false;
        for(auto& choice:result.at("comparisons"))
            seen|=num(choice,"firstCard")==4&&num(choice,"samples")>0;
        expect("alpha keep-drinks search",seen,1);
        auto row=exam;
        row["turn"]=12;row["currentParameterType"]=3;
        row["cards"]["4"]["affectGrowEffectIdList"]={"g_effect-lesson_add-60","g_effect-cost_reduce-2"};
        expect("alpha boosted last turn",num(solve(row,2),"firstCard"),4);
    });
    auto withMission=[](Json row,const string& id){
        for(const char* key:{"judgeParameterVocal","judgeParameterVisual","judgeParameterDance","currentTurnTotalConsumeStamina"})
            if(!row.contains(key))row[key]=0;
        row["statusList"].push_back({{"class","TriggerMissionStatusEffect"},{"triggerId",id},{"achieveCount",0}});
        row["refineMissions"].push_back({{"produceExamTriggerId",id},{"number",1},{"quantity",8},{"thresholdTriggerCount",1}});
        return row;
    };
    int edgeChecks=0;
    for(auto& key:cfg.at("missions")){
        auto id=key.get<string>();
        check(id,[&]{
            Position p(withMission(exam,id));
            auto c=p.core.get();
            auto t=trig_row(c,p.db.id(id));
            if(!t||!t->n_phase||c->g.st.n_missions!=1||p.tops.partial)throw Error("mission not restored");
            int phase=int(P64(c,t->phase_off)[0]);
            count_missions(c,phase,nullptr,t->n_pval?P64(c,t->pval_off)[0]:0);
            expect(id,c->unsup,0);
            if(phase==23)expect(id+" interval",c->g.st.mission_hits[0],1);
            ++missions;
            for(const auto& test:cfg.at("missionEdges").at(id)){
                auto row=exam;
                row.update(test.at("row"));
                for(auto& n:row.at("lost"))
                    row["cards"][n.dump()]={{"id","p_card-01-ref-1_099"},{"up",0}};
                Position boundary(withMission(row,id));
                auto b=boundary.core.get();
                count_missions(b,int(num(test,"phase")),nullptr,num(test,"count"));
                expect(id+(num(test,"hit")?" positive":" negative"),
                       b->unsup||boundary.tops.partial||b->g.st.n_missions!=1?-1:b->g.st.mission_hits[0],num(test,"hit"));
                tests.back()["table"]="triggers";tests.back()["id"]=id;
                ++edgeChecks;
            }
            bool needsSplit=false;
            for(int i=0;i<t->n_fst;++i){
                auto f=P64(c,t->fst_off)[i];needsSplit|=f>=61&&f<=63;
            }
            if(needsSplit){
                Position course(withMission(lesson,id));
                expect(id+" course fallback",course.tops.partial&&!course.core->g.st.n_missions,1);
                ++split;
            }
        });
    }
    expect("missions present",missions>0,1);
    check("mission identity",[&]{
        auto row=withMission(exam,"e_trigger-refine_plan1-exam_mission-028");
        row["statusList"][0]["achieveCount"]=1;
        row["statusList"].push_back(Json(row["statusList"][0]));
        row["refineMissions"].push_back(Json(row["refineMissions"][0]));
        row["refineMissions"][1].update(Json{{"number",2},{"produceExamTriggerId","e_trigger-refine_plan1-exam_mission-054"}});
        Position p(row);
        expect("duplicate mission partial",p.tops.partial,1);
        expect("duplicate reward counted once",p.tops.reward(p.core->g.st),8);
        auto grouped=row;
        grouped["refineMissions"].erase(1);
        grouped["refineMissions"][0]["thresholdTriggerCount"]=2;
        for(auto& status:grouped["statusList"])status["missionId"]=status.at("triggerId");
        Position summed(grouped);
        expect("same mission progress combined",summed.core->g.st.mission_hits[0],2);
        expect("summed reward granted once",summed.tops.reward(summed.core->g.st),8);
        expect("summed progress known",summed.tops.partial,0);
        row["statusList"][1]["triggerId"]="e_trigger-refine_plan1-exam_mission-054";
        row["refineMissions"][0]["resourceType"]=1;
        row["refineMissions"][1]["resourceType"]=2;
        Position q(row);
        expect("distinct resources",q.tops.mixedRewards,1);
        expect("distinct goals",q.tops.reward(q.core->g.st),2);
    });
    check("rewards",[&]{
        string id="e_trigger-refine_plan1-exam_mission-001";
        Position p(withMission(exam,id));
        auto c=p.core.get();
        auto& s=c->g.st;
        p.tops.configure(1,p.tops.mode.target(),false);
        s.score=90000;s.score_vocal=399;
        count_missions(c,5,nullptr,0);
        expect("below threshold",s.mission_hits[0],0);
        auto high=p.tops.value(*c);
        s.score=80000;s.score_vocal=400;
        count_missions(c,5,nullptr,0);
        expect("at threshold",s.mission_hits[0],1);
        expect("mission reward",p.tops.reward(s),8);
        expect("reward after qualifying",p.tops.value(*c).beats(high),1);
        s.score=p.tops.target-1;
        expect("qualify before reward",high.beats(p.tops.value(*c)),1);
        p.tops.mode.section=Tops::lastSection;
        p.tops.configure(1,p.tops.mode.target(),false);
        expect("final section score",p.tops.carry,0);
        auto result=solve(withMission(lesson,id),1);
        expect("partial course still solves",num(result,"score"),18);
        expect("partial course notice",flag(result.at("tops"),"partial"),1);
    });
    goalMode=0;manualTarget=0;
    return {{"sections",sections},{"cardPlays",actions},{"customizations",customs},
            {"missions",missions},{"missionEdges",edgeChecks},{"split",split},{"assertions",tests.size()-before}};
}
} // namespace ExamMobile
