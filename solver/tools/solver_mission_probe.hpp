#pragma once
namespace ExamMobile {
inline Json CheckSpecialMissions(const Json& data,Json& tests){
    const auto count=tests.size();
    const auto& exam=data.at("tops").at(1);
    const auto& course=data.at("tops").at(0);
    const auto& cfg=data.at("config");
    auto expect=[&](const string& name,int64_t got,int64_t want,const string& id=""){
        Json test{{"case","mission "+name},{"actual",got},{"expected",want},{"ok",got==want}};
        if(!id.empty()){test["table"]="effects";test["id"]=id;}
        tests.push_back(std::move(test));
    };
    auto scenario=[&](const string& name,auto check){
        try{check();}
        catch(const std::exception& e){tests.push_back({{"case","mission "+name},{"error",e.what()},{"ok",false}});}
    };
    int levels=0;
    for(const auto& def:cfg.at("encoreLevels")){
        const auto name=str(def,"card")+"/"+to_string(num(def,"up"));
        const auto id=str(def,"effect");
        scenario(name,[&]{
            auto row=exam;
            row["cards"]["1"]={{"id",str(def,"card")},{"up",num(def,"up")}};
            row["hand"]={2,3,4};row["lost"]={1};
            row["cards"]["2"]={{"id","p_card-02-ido-3_211"},{"up",0}};
            row["cards"]["3"]={{"id","p_card-01-ido-3_213"},{"up",0}};
            row["currentTurnHandCardList"]=Json::array();
            for(int n:{2,3,4})row["currentTurnHandCardList"].push_back({{"id",row.at("cards").at(to_string(n)).at("id")},{"upgradeCount",0}});
            row["planType"]=str(def,"card")[8]-'0';
            Position p(row);
            auto c=p.core.get();
            auto& st=c->g.st;
            const auto slot=p.slots.at(1);
            const auto e=eff_ptr(c,p.db.id(id));
            if(!e||e->type!=219)throw Error("encore effect missing");
            const auto& card=c->res[slot];
            int links=0;
            for(int i=0;i<card.n_play;++i)if(card.play[i].effect==e->id&&card.play[i].once)++links;
            expect(name+" single first-play link",links,1,id);
            tests.back()["table"]="cards";tests.back()["id"]=name;
            st.turn=c->g.s_turn=st.limit_turn-1;
            st.playing_card=slot;
            st.stamina=st.max_stamina=100;
            st.aggressive=30;st.review=20;st.lesson_buff=30;
            st.parameter_buff_remaining=35;st.parameter_buff_until_turn=st.turn+34;
            st.full_power_point_sum=20;st.preservation_change_count=3;
            st.idol_status_type=GK_STANCE_FULL_POWER;
            apply_effect(c,e,1000);
            st.playing_card=-1;
            if(c->unsup||st.n_tes!=1)throw Error("encore not installed");
            auto& t=st.tes[0];
            expect(name+" owner",t.owner_card,slot,id);
            expect(name+" enchant",t.enchant_id,p.db.id(str(def,"enchant")),id);
            expect(name+" trigger",t.trigger,p.db.id(str(def,"trigger")),id);
            expect(name+" limit",t.limit_count,num(def,"count"),id);
            expect(name+" per turn",t.limit_count_in_turn,num(def,"perTurn"),id);
            expect(name+" once",once_play_effect_done(c,slot,e),1,id);
            const auto tr=trig_row(c,t.trigger);
            if(!tr||tr->n_phase!=1)throw Error("invalid encore trigger");
            const int phase=int(P64(c,tr->phase_off)[0]);
            const int interval=tr->n_pval?int(P64(c,tr->pval_off)[0]):0;
            st.turn=c->g.s_turn=st.limit_turn;
            CardView pc{};pc.slot=p.slots.at(2);resolved_copy(&pc.r,&c->res[pc.slot]);
            t.skip_card_played_once=t.skip_play_count_once=0;
            auto fire=[&]{
                if(phase==52||phase==53){
                    const int kind=phase==52?31:42;
                    for(int j=0;j<interval&&!c->unsup;++j)count_up_interval_body(c,kind,1000);
                }else{
                    if(phase==25)t.phase_count=interval;
                    if(phase==22)t.interval22_origin=st.turn-interval;
                    dispatch(c,phase,&pc,phase==22?st.turn:0,1000);
                }
            };
            fire();
            expect(name+" first trigger",t.spent_total,1,id);
            tests.back()["table"]="triggers";tests.back()["id"]=str(def,"trigger");
            expect(name+" one automatic play",st.n_force,1,id);
            if(st.n_force)expect(name+" replay own card",st.force[0],slot,id);
            fire();
            expect(name+" per-turn limit",st.n_force,1,id);
            if(!c->unsup&&st.n_force==1){
                auto played=st.play_count;
                drain_force_plays(c,0);
                expect(name+" automatic play counted",st.play_count-played,1,id);
                expect(name+" no duplicate enchant",std::count_if(st.tes,st.tes+st.n_tes,
                    [&](const TES& item){return item.owner_card==slot&&item.enchant_id==e->enchant;}),1,id);
            }
            expect(name+" playback supported",c->unsup,0,id);
            ++levels;
        });
    }
    expect("encore coverage",levels,cfg.at("encoreLevels").size());
    expect("encore present",levels>0,1);
    scenario("refine 043 persistent effects",[&]{
        const string id="e_trigger-refine_plan1-exam_mission-043";
        const string encore="e_effect-exam_status_enchant_encore-0001-02-inf-enchant-p_card-01-ido-3_202-enc02";
        auto row=exam;
        row["cards"]["1"]={{"id","p_card-01-ido-3_202"},{"up",1}};
        row["currentTurnHandCardList"][0].update(Json{{"id","p_card-01-ido-3_202"},{"upgradeCount",1}});
        row["refineMissions"].push_back({{"number",1},{"produceExamTriggerId",id},{"thresholdTriggerCount",1},{"quantity",1}});
        auto& effects=row["statusList"];
        effects.push_back({{"class","TriggerMissionStatusEffect"},{"triggerId",id},{"achieveCount",0}});
        effects.push_back({{"class","TriggerEffectStatusEffect"},{"statusEnchantId","enchant-p_card-01-men-2_038-enc01"}});
        for(bool restored:{false,true}){
            if(restored)effects.push_back({{"class","TriggerEffectStatusEffect"},{"triggerCardNumber",1},
                {"statusEnchantId","enchant-p_card-01-ido-3_202-enc02"},{"turnCount",1},{"isEncoreEnchant",true}});
            Position p(row);auto c=p.core.get();auto& st=c->g.st;
            if(!restored){
                auto e=eff_ptr(c,p.db.id(encore));
                if(!e||e->type!=219)throw Error("missing encore installer");
                st.playing_card=p.slots.at(1);
                apply_effect(c,e,1000);
                st.playing_card=-1;
            }
            if(c->unsup||st.n_tes!=2||st.n_missions!=1)throw Error("invalid refine 043 setup");
            count_missions(c,5,nullptr,0);
            expect(restored?"043 excludes restored encore":"043 excludes installed encore",st.mission_hits[0],0);
            p.status(Json{{"class","TriggerEffectStatusEffect"},{"turnCount",0},
                {"statusEnchantId","enchant-p_ef-lesson_sp-lesson_buff-enc01"}});
            if(st.n_tes!=3)throw Error("missing one-shot turn timer");
            count_missions(c,5,nullptr,0);
            expect(restored?"043 excludes timer alongside restored encore":"043 excludes timer alongside installed encore",st.mission_hits[0],0);
            // The same card also grants an ordinary end-turn effect, which still counts.
            p.status(Json{{"class","TriggerEffectStatusEffect"},{"triggerCardNumber",1},
                {"statusEnchantId","enchant-p_card-01-ido-3_202-enc01"},{"isTurnLimited",true},{"turn",2}});
            count_missions(c,5,nullptr,0);
            expect(restored?"043 counts restored ordinary effect":"043 counts ordinary effect",st.mission_hits[0],1);
        }
    });
    const string stage26="e_trigger-exam_end_turn-debuff_count_up-2-remaining_turn-1-for_tower_stage26";
    const string stage27="e_trigger-exam_end_turn-not-card_search_count_up-6-p_card_search-ssr-lost-remaining_turn-1-for_tower_stage27";
    auto tower=[&](int lost,bool debuffs){
        Json row=course;
        row.update(Json{{"mode","Tower"},{"settingId","p_exam_setting-1"},{"clearBorder",3},
            {"hasLimit",false},{"limitBorder",-1},{"judgeParameter",100},{"isStaticNpcScore",true},
            {"auditionNpcDataList",Json::array({Json{{"currentScore",100}},Json{{"currentScore",75}}})}});
        row["towerRanks"]=Json::array();
        for(int stars:{1,2,3}){
            Json grade={{"rank",stars},{"examBattleRank",4-stars},{"triggers",Json::array()}};
            if(stars==3)for(const auto& id:{stage26,stage27})
                grade["triggers"].push_back({{"id",id},{"count",1},{"achieveCount",0}});
            row["towerRanks"].push_back(grade);
        }
        if(debuffs)row["statusList"]=Json::array({Json{{"class","BlockAddDownStatusEffect"},{"turn",1}},
            Json{{"class","StaminaConsumptionAddStatusEffect"},{"turn",1}}});
        for(int i=0;i<lost;++i){
            row["lost"].push_back(i+11);
            row["cards"][to_string(i+11)]={{"id","p_card-01-act-3_032"},{"up",0}};
        }
        return row;
    };
    auto solve=[](const Json& row,int goal,int target){
        goalMode=goal;manualTarget=target;
        Json result;
        Solve(row,1,goal==2,target,[]{return true;},[&](Json obj){result=std::move(obj);});
        if(str(result,"state")!="done")throw Error("missing task result");
        return result;
    };
    scenario("tower conditions",[&]{
        for(int lost:{5,6})for(bool debuff:{false,true}){
            Position p(tower(lost,debuff));
            auto c=p.core.get();
            auto& st=c->g.st;
            if(st.n_missions!=2)throw Error("mission binding failed");
            count_missions(c,5,nullptr,0);
            expect("tower stage 26",st.mission_hits[0],debuff);
            expect("tower stage 27",st.mission_hits[1],lost<6);
            const auto progress=p.tops.preview(p.db,*c,*c);
            expect("tier conjunction",num(progress,"stars"),debuff&&lost==5?3:2);
            st.score=99;
            expect("star requires rank too",num(p.tops.preview(p.db,*c,*c),"stars"),2);
        }
        auto row=tower(5,true);
        row["cards"]["1"]={{"id","p_card-01-ido-3_013"},{"up",0}};
        row["currentTurnHandCardList"][0]["id"]="p_card-01-ido-3_013";
        row["stamina"]=row["maxStamina"]=100;
        for(int goal:{0,1,2}){
            prioritizeMissions=true;
            auto focused=solve(row,goal,100);
            expect("first place and three stars "+to_string(goal),num(focused.at("mission"),"stars"),3);
            prioritizeMissions=false;
            auto high=solve(row,goal,100);
            expect("preview disabled priority "+to_string(goal),flag(high.at("mission"),"enabled"),0);
            if(!goal){
                expect("unconstrained score",num(high,"score")>num(focused,"score"),1);
                expect("score-only two stars",num(high.at("mission"),"stars"),2);
            }
        }
        prioritizeMissions=true;
        auto missing=tower(5,true);
        missing["towerRanks"][2]["triggers"][0].erase("achieveCount");
        auto unknown=solve(missing,0,0);
        expect("unknown progress is not three stars",flag(unknown.at("mission"),"known"),0);
        expect("unknown progress is not complete",flag(unknown.at("mission"),"complete"),0);
        auto failed=solve(tower(6,false),1,100);
        expect("score alone",flag(failed,"scoreMet"),1);
        expect("incomplete stars do not count as full success",flag(failed,"targetMet"),0);
    });
    prioritizeMissions=true;
    for(int section:{1,10})scenario("refine priority "+to_string(section),[&]{
        auto row=exam;
        row["refineSectionNumber"]=section;
        string id="e_trigger-refine_plan1-exam_mission-028";
        row["statusList"].push_back({{"class","TriggerMissionStatusEffect"},{"triggerId",id},{"achieveCount",0}});
        row["refineMissions"].push_back({{"number",1},{"produceExamTriggerId",id},{"thresholdTriggerCount",1},{"quantity",1}});
        Position p(row);auto c=p.core.get();auto& st=c->g.st;
        p.tops.configure(0,0,false);
        st.score=90000;auto high=p.tops.value(*c);
        st.score=80000;st.mission_hits[0]=1;
        expect("reward ahead of excess score",p.tops.value(*c).beats(high),1);
        st.score=79000;
        expect("clear before reward",high.beats(p.tops.value(*c)),1);
        p.tops.priority=false;
        st.score=80000;
        expect("off prioritizes points",high.score>p.tops.value(*c).score&&p.tops.value(*c).major==0,1);
    });
    scenario("course priorities",[&]{
        auto row=course;
        const string id="e_trigger-refine_plan1-exam_mission-054";
        row["statusList"].push_back({{"class","TriggerMissionStatusEffect"},{"triggerId",id},{"achieveCount",0}});
        row["refineMissions"].push_back({{"number",1},{"produceExamTriggerId",id},{"thresholdTriggerCount",1},{"quantity",2}});
        Position p(row);auto c=p.core.get();auto& st=c->g.st;
        st.score=18;auto perfect=p.tops.value(*c);
        st.score=17;st.mission_hits[0]=1;
        expect("perfect before reward",perfect.beats(p.tops.value(*c)),1);
        st.score=18;st.stamina=20;
        expect("mission before remaining HP",p.tops.value(*c).beats(perfect),1);
    });
    prioritizeMissions=true;goalMode=0;manualTarget=0;
    return {{"assertions",tests.size()-count},{"levels",levels}};
}
} // namespace ExamMobile
