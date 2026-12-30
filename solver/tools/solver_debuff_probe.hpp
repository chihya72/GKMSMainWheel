#pragma once
namespace ExamMobile {
inline Json CheckDebuffs(const Json& data, Json& tests) {
    const auto before=tests.size();
    const auto& exam=data.at("tops").at(1);
    int scenarios=0;
    auto scenario=[&](const string& name,auto run){
        ++scenarios;
        auto expect=[&](const string& check,int64_t actual,int64_t expected){
            tests.push_back({{"case","debuff "+name+" "+check},{"actual",actual},
                             {"expected",expected},{"ok",actual==expected}});
        };
        try { run(expect); }
        catch(const std::exception& e){
            tests.push_back({{"case","debuff "+name},{"error",e.what()},{"ok",false}});
        }
    };
    const string trigger="e_trigger-exam_end_turn-debuff_count_up-2-remaining_turn-1-for_tower_stage26";
    const string group="p_exam_gimmick-tower_001-exam_review-0001-stage_026";
    auto down=[](int value,int turns,int uid){
        return Json{{"class","LessonParameterMultipleDownStatusEffect"},{"uid",uid},{"value",value},
                    {"turn",turns},{"isTurnLimited",turns>0},{"isPassingTurnStart",true}};
    };
    const Json block={{"class","BlockAddDownStatusEffect"},{"uid",12},{"turn",-1},{"isTurnLimited",false}};
    const Json cost={{"class","StaminaConsumptionAddFixStatusEffect"},{"uid",13},{"value",2},
                     {"turn",-1},{"isTurnLimited",false}};
    auto tower=exam;
    // The rank cutoffs isolate the real stage-26 predicate from placement.
    tower.update(Json{{"mode","Tower"},{"settingId","p_exam_setting-1"},{"planType",2},
        {"turn",14},{"limitTurn",14},{"extraTurn",0},{"remainTurn",1},{"clearBorder",3},
        {"turnTargetStatusParameterTypeList",std::vector<int>(14,1)},{"currentParameterType",1},
        {"judgeParameter",100},{"hasLimit",false},{"limitBorder",-1},{"isStaticNpcScore",true},
        {"auditionNpcDataList",Json::array({Json{{"currentScore",90}},Json{{"currentScore",80}}})},
        {"towerRanks",Json::array()},{"statusList",Json::array({down(200,-1,11)})},{"itemList",Json::array()}});
    for(int stars=1;stars<=3;++stars){
        Json grade={{"rank",stars},{"examBattleRank",4-stars},{"triggers",Json::array()}};
        if(stars==3)grade["triggers"].push_back({{"id",trigger},{"count",1},{"achieveCount",0}});
        tower["towerRanks"].push_back(grade);
    }
    auto use=[](Position& p,const string& id){
        auto c=p.core.get();
        const auto e=eff_ptr(c,p.db.id(id));
        if(!e)throw Error("missing effect "+id);
        apply_effect(c,e,1000);
        if(c->unsup)throw Error("effect failed "+id);
    };
    const string cleanse="e_effect-exam_debuff_recover-0001";
    for(bool both:{false,true})scenario(both?"distinct turns":"permanent only",[&](auto expect){
        auto row=tower;
        if(both)row["statusList"].push_back(down(600,2,37));
        Position p(row);auto c=p.core.get();auto& s=c->g.st;
        if(!p.tops.tower.active()||s.n_missions!=1||s.mission_trigger[0]!=p.db.id(trigger))
            throw Error("tower condition not restored");
        expect("active",active_debuff_count(c),both?2:1);
        count_missions(c,5,nullptr,0);
        expect("hits",s.mission_hits[0],both);
        expect("stars",num(p.tops.tower.preview(s,p.tops.mode,true),"stars"),both?3:2);
        expect("supported",c->unsup,0);
    });
    scenario("real review item",[&](auto expect){
        auto row=tower;
        row["statusList"].push_back({{"class","ReviewStatusEffect"},{"value",6}});
        row["itemList"].push_back({{"id","pitem_02-3-291-0"},{"fireCount",0},{"fireLimit",1}});
        row["statusList"].push_back({{"class","TriggerEffectStatusEffect"},
            {"statusEnchantId","enchant-p_item_effect_02-3-291-0-enc01"},
            {"triggerItemId","pitem_02-3-291-0"},{"isItemDirectEnchant",true},
            {"isCountLimited",true},{"count",1},{"turn",-1},{"isTurnLimited",false}});
        Position p(row);auto c=p.core.get();auto& s=c->g.st;
        if(s.n_tes!=1)throw Error("item not restored");
        const auto tr=trig_row(c,s.tes[0].trigger);
        if(!tr||tr->n_phase!=1)throw Error("missing turn-start trigger");
        s._in_turn_start=1;
        dispatch(c,int(P64(c,tr->phase_off)[0]),nullptr,0,1000);
        s._in_turn_start=0;
        expect("triggered",s.tes[0].spent_total,1);
        expect("active",active_debuff_count(c),2);
        expect("permil",llround(s.lesson_parameter_multiple_down*1000),800);
        count_missions(c,5,nullptr,0);
        expect("hits",s.mission_hits[0],1);
        use(p,cleanse);
        expect("one survives",active_debuff_count(c),1);
        expect("permanent survives",llround(s.lesson_parameter_multiple_down*1000),200);
    });
    scenario("turn 14 gimmick and UID order",[&](auto expect){
        auto row=tower;
        row["gimmickGroupId"]=group;
        row["statusList"].push_back(cost);
        row["statusList"].push_back(down(600,1,21));
        row["statusList"].push_back(block);
        Position p(row);auto c=p.core.get();auto& s=c->g.st;
        const auto it=std::find_if(p.effects.begin(),p.effects.end(),[](const auto& g){
            return g.start_turn==14&&g.field_status_type==58&&g.field_status_value==4;
        });
        if(it==p.effects.end())throw Error("missing stage-26 turn-14 gimmick");
        expect("four objects",active_debuff_count(c),4);
        expect("enabled",gimmick_field_matches(c,&*it),1);
        use(p,cleanse);
        expect("three objects",active_debuff_count(c),3);
        expect("disabled",gimmick_field_matches(c,&*it),0);
        expect("UID 21 removed",llround(s.lesson_parameter_multiple_down*1000),200);
        use(p,cleanse);
        expect("UID 13 removed",s.stamina_consumption_add_fix,0);
        expect("UID 12 retained",s.block_add_down,1);
    });
    scenario("same duration keeps original UID",[&](auto expect){
        auto row=tower;
        row["statusList"].push_back(down(600,2,21));
        auto latest=block;latest["uid"]=25;
        row["statusList"].push_back(latest);
        Position p(row);auto& s=p.core->g.st;
        use(p,"e_effect-exam_lesson_value_multiple_down-0100-02");
        expect("layers",s.lesson_parameter_multiple_down_layers.n,2);
        expect("sum",llround(s.lesson_parameter_multiple_down*1000),900);
        use(p,cleanse);
        expect("newer block removed",s.block_add_down,0);
        use(p,cleanse);
        expect("entire merged object removed",llround(s.lesson_parameter_multiple_down*1000),200);
    });
    scenario("multi-cleanse out of order",[&](auto expect){
        auto row=tower;
        row["statusList"]=Json::array({down(600,2,37),down(200,-1,11),down(50,1,25)});
        Position p(row);auto c=p.core.get();
        use(p,"e_effect-exam_debuff_recover-0002");
        expect("one left",active_debuff_count(c),1);
        expect("oldest left",llround(c->g.st.lesson_parameter_multiple_down*1000),200);
        use(p,"e_effect-exam_debuff_recover");
        expect("all removed",active_debuff_count(c),0);
    });
    scenario("cost and draw objects",[&](auto expect){
        auto row=tower;
        row["statusList"]=Json::array({cost});
        Position p(row);auto c=p.core.get();auto& s=c->g.st;
        use(p,"e_effect-exam_stamina_consumption_add_fix-0001-inf");
        expect("fold permanent",active_debuff_count(c),1);
        use(p,"e_effect-exam_stamina_consumption_add_fix-0002-01");
        expect("two costs",active_debuff_count(c),2);
        expect("cost sum",s.stamina_consumption_add_fix,5);
        use(p,cleanse);
        expect("permanent cost",s.stamina_consumption_add_fix,3);
        for(int i=0;i<2;++i)use(p,"e_effect-exam_gimmick_start_turn_card_draw_down-0001-03");
        expect("separate draw reductions",active_debuff_count(c),3);
        use(p,cleanse);
        expect("one draw reduction left",s.card_draw_down_layers.n,1);
    });
    scenario("expiry",[&](auto expect){
        auto row=tower;row["turn"]=13;row["remainTurn"]=2;
        row["statusList"].push_back(down(600,1,21));
        Position p(row);auto c=p.core.get();
        expect("before",active_debuff_count(c),2);
        state_start_turn_pre(c,14,1,1000);
        expect("after",active_debuff_count(c),1);
        expect("permanent survives",llround(c->g.st.lesson_parameter_multiple_down*1000),200);
        expect("supported",c->unsup,0);
    });
    auto expiryRow=tower;
    expiryRow.update(Json{{"turn",9},{"limitTurn",18},{"remainTurn",10},{"judgeParameter",0},
        {"turnTargetStatusParameterTypeList",std::vector<int>(18,1)},{"statusList",Json::array()}});
    expiryRow.erase("towerRanks");
    auto start=[](Core* c,int turn){
        c->g.s_turn=turn;
        state_start_turn_pre(c,turn,1,1000);
        c->g.st._in_turn_start=0;
        if(c->unsup)throw Error("turn start failed");
    };
    const string panic="e_effect-exam_panic-01";
    const string extra="e_effect-exam_stamina_consumption_add_fix-0002-inf";
    // The review tower's real gimmicks apply Panic on turns 10 and 15
    // when below the score thresholds. Compare to the first application on 15.
    for(bool first:{false,true})scenario(first?"tower 12 panic reapplied":"panic first on 15",[&](auto expect){
        auto row=expiryRow;
        if(first)row["gimmickGroupId"]="p_exam_gimmick-tower_001-exam_review-0001-stage_012";
        Position p(row);auto c=p.core.get();auto& s=c->g.st;
        const auto key=c->M->sid_debuff_kind[78];
        start(c,10);
        expect("turn 10",panic_active(c),first);
        const auto original=debuff_sequence(c,key);
        for(int turn=11;turn<=14;++turn)start(c,turn);
        expect("old panic expired",panic_active(c),0);
        expect("old UID retired",debuff_sequence(c,key),0);
        use(p,extra);
        const auto before=s._debuff_seq;
        start(c,15);
        if(!first)use(p,panic);
        expect("both active",active_debuff_count(c),2);
        expect("newest UID",debuff_sequence(c,key)>before&&before>original,1);
        use(p,cleanse);
        expect("new panic removed",panic_active(c),0);
        expect("older stamina penalty retained",s.stamina_consumption_add_fix,2);
    });
    scenario("live panic extension",[&](auto expect){
        auto row=expiryRow;
        row["statusList"].push_back({{"class","PanicStatusEffect"},{"uid",31},
            {"turn",1},{"isTurnLimited",true},{"isPassingTurnStart",true}});
        for(const auto& number:row.at("hand")){
            auto& card=row["cards"].at(number.dump());
            card.update({{"hasPanicStaminaFix",true},{"panicStaminaFix",2},
                         {"panicStaminaUntilTurn",row.at("turn")}});
        }
        Position p(row);auto c=p.core.get();auto& s=c->g.st;
        const auto key=c->M->sid_debuff_kind[78];
        use(p,extra);
        use(p,"e_effect-exam_panic-04");
        expect("original UID",debuff_sequence(c,key),31);
        expect("extended",s.panic_until_turn>s.turn,1);
        use(p,cleanse);
        expect("older panic survives",panic_active(c),1);
        expect("newer stamina penalty removed",s.stamina_consumption_add_fix,0);
    });
    // Other one-turn scalar statuses, independent layers and search-specific
    // restrictions all retire their old UID before fresh turn-start triggers.
    for(const string id:{"e_effect-exam_block_restriction-01","e_effect-exam_block_add_down-01",
        "e_effect-exam_stamina_consumption_add-01","e_effect-exam_buff_consumption_add-01",
        "e_effect-exam_gimmick_parameter_debuff-01","e_effect-exam_gimmick_slump-01",
        "e_effect-stance_lock-01","e_effect-exam_stamina_consumption_add_fix-0001-01",
        "e_effect-exam_gimmick_start_turn_card_draw_down-0002-01",
        "e_effect-exam_lesson_value_multiple_down-0050-01",
        "e_effect-exam_gimmick_play_card_limit-01-p_card_search-active_skill-deck_all"}){
        scenario("reapply "+id,[&](auto expect){
            Position p(expiryRow);auto c=p.core.get();auto& s=c->g.st;
            const auto e=eff_ptr(c,p.db.id(id));
            if(!e||e->type<0||e->type>=220)throw Error("missing one-turn effect "+id);
            const auto key=e->type==113?-e->search-2:c->M->sid_debuff_kind[e->type];
            use(p,id);
            expect("initial",active_debuff_count(c),1);
            start(c,10);
            expect("still live",active_debuff_count(c),1);
            state_end_turn(c,0,1000,0);
            if(c->unsup)throw Error("turn end failed");
            start(c,11);
            expect("expired",active_debuff_count(c),0);
            expect("UID retired",debuff_sequence(c,key),0);
            use(p,e->type==84?"e_effect-exam_block_add_down-inf":extra);
            use(p,id);
            expect("reapplied",active_debuff_count(c),2);
            use(p,cleanse);
            expect("one left",active_debuff_count(c),1);
            expect("older penalty survives",e->type==84?int(s.block_add_down):int(s.stamina_consumption_add_fix==2),1);
        });
    }
    const string zero="e_trigger-refine_plan1-exam_mission-052";
    const string other="e_trigger-refine_plan1-exam_mission-028";
    for(const string variant:{"absent","null","negative","failed","zero","spent","earned"}){
        scenario("052 "+variant,[&](auto expect){
            auto row=exam;
            row.erase("currentTurnTotalConsumeStamina");
            if(variant=="null")row["currentTurnTotalConsumeStamina"]=nullptr;
            if(variant=="negative")row["currentTurnTotalConsumeStamina"]=-1;
            if(variant=="failed")row["solverErrors"]["currentTurnTotalConsumeStamina"]="missing";
            if(variant=="zero"||variant=="failed")row["currentTurnTotalConsumeStamina"]=0;
            if(variant=="spent")row["currentTurnTotalConsumeStamina"]=4;
            for(const auto& id:{zero,other}){
                row["statusList"].push_back({{"class","TriggerMissionStatusEffect"},{"triggerId",id},
                    {"missionId",id},{"achieveCount",int(id==other||variant=="earned")}});
                row["refineMissions"].push_back({{"number",id==zero?1:2},{"produceExamTriggerId",id},
                    {"thresholdTriggerCount",1},{"quantity",id==zero?1:2},{"resourceType",14}});
            }
            Position p(row);auto c=p.core.get();
            const bool known=variant=="zero"||variant=="spent"||variant=="earned";
            const bool earned=variant=="zero"||variant=="earned";
            expect("partial",p.tops.partial,!known);
            count_missions(c,5,nullptr,0);
            expect("reward with other task",p.tops.reward(c->g.st),earned?3:2);
            expect("complete",flag(p.tops.preview(p.db,*c,*c),"complete"),earned);
            if(variant=="earned"){
                expect("no duplicate credit on missing consumption",c->g.st.mission_hits[0],1);
                ++c->g.st.turn;
                count_missions(c,5,nullptr,0);
                expect("later zero-consumption turn counts",c->g.st.mission_hits[0],2);
            }
            expect("supported",c->unsup,0);
        });
    }
    return {{"assertions",tests.size()-before},{"scenarios",scenarios}};
}
}
