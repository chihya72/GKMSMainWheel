#pragma once

namespace ExamMobile {
inline Json CheckFocus(const Json& data,Json& tests){
    const auto before=tests.size();
    int scenarios=0;
    auto scenario=[&](const string& label,auto run){
        ++scenarios;
        auto expect=[&](const string& name,int64_t got,int64_t want){
            tests.push_back({{"case","Focus "+label+" "+name},{"actual",got},{"expected",want},{"ok",got==want}});
        };
        try{
            auto row=data.at("tops").at(1);
            row.update(Json{{"mode","Tower"},{"settingId",""},{"turn",1},{"limitTurn",6},{"block",0},
                {"turnTargetStatusParameterTypeList",{1,1,1,1,1,1}},{"vocalBonusPermil",1000},
                {"hand",{1,2,3}},{"deck",{4,5,6,7,8,9,10,11,12,13,14,15}},
                {"currentTurnHandCardList",Json::array()},{"auditionNpcDataList",Json::array()}});
            for(int i=1;i<=15;++i){
                row["cards"][to_string(i)]={{"id","p_card-00-act-0_001"},{"up",0}};
                if(i<=3)row["currentTurnHandCardList"].push_back({{"id","p_card-00-act-0_001"},{"upgradeCount",0}});
            }
            run(row,expect);
        }catch(const std::exception& e){
            tests.push_back({{"case","Focus "+label},{"ok",false},{"error",e.what()}});
        }
    };
    auto lead=[](Json& row,const string& id){
        row["cards"]["1"]["id"]=id;
        row["currentTurnHandCardList"][0]["id"]=id;
    };
    auto step=[](Core* c,int kind,int slot){
        if(session_step(c,kind,slot)||c->unsup)throw Error("Focus replay failed at turn "+to_string(c->g.st.turn));
    };
    auto item=[](Json& row,const string& id,const string& enchant,int count){
        row["itemList"]=Json::array({Json{{"id",id},{"fireCount",0},{"fireLimit",0}}});
        row["statusList"].push_back({{"class","TriggerEffectStatusEffect"},{"isCountLimited",true},{"count",count},
            {"statusEnchantId",enchant},{"triggerItemId",id},{"isItemDirectEnchant",true}});
    };
    // Only direct positive gains may spend a charge of 放課後のらくがき+.
    for(const auto& [id,gain]:std::vector<std::pair<string,int>>{
            {"p_card-01-sup-3_254",5},{"p_card-01-ido-3_102",3},{"p_card-01-ido-3_151",4}}){
        scenario("direct "+id,[&](Json& row,auto expect){
            lead(row,id);
            row["playableValueAddCount"]=1;
            row["statusList"]=Json::array({Json{{"class","LessonBuffStatusEffect"},{"value",10}},
                Json{{"class","ParameterBuffStatusEffect"},{"turn",4}}});
            item(row,"pitem_00-2-016-1","enchant-p_item_effect_00-2-016-1-enc01",2);
            Position p(row);
            step(p.core.get(),0,0);
            const auto& s=p.core->g.st;
            expect("focus with item",s.lesson_buff,10+gain+2);
            expect("one use",s.n_tes?s.tes[0].spent_total:-1,1);
        });
    }
    scenario("indirect conversion",[&](Json& row,auto expect){
        row["statusList"]=Json::array({Json{{"class","LessonBuffStatusEffect"},{"value",10}},
            Json{{"class","ParameterBuffStatusEffect"},{"turn",4}}});
        item(row,"pitem_00-2-016-1","enchant-p_item_effect_00-2-016-1-enc01",2);
        Position p(row);
        auto c=p.core.get();
        ++c->indirect_depth;
        for(auto id:{"e_effect-exam_lesson_add_multiple_lesson_buff-0300","e_effect-exam_lesson_buff_depend_parameter_buff-1000-01"}){
            const auto* e=eff_ptr(c,p.db.id(id));
            if(!e)throw Error(string("Missing effect ")+id);
            apply_effect(c,e,1000);
        }
        --c->indirect_depth;
        expect("native errors",c->unsup,0);
        expect("only intrinsic gains",c->g.st.lesson_buff,17);
        expect("item untouched",c->g.st.n_tes?c->g.st.tes[0].spent_total:-1,0);
    });
    // なりきりデビル spends two focus. 水も滴る王子様 converts the
    // remaining amount at the next active play, then grants one focus.
    for(int initial:{2,4})scenario("convert "+to_string(initial-2)+" focus",[&](Json& row,auto expect){
        row["turn"]=3;
        lead(row,"p_card-01-sup-3_253");
        row["statusList"]=Json::array({Json{{"class","LessonBuffStatusEffect"},{"value",initial}}});
        item(row,"pitem_01-3-175-0","enchant-p_item_effect_01-3-175-0-enc01",1);
        Position p(row);
        auto c=p.core.get();
        step(c,0,0);
        const auto& s=c->g.st;
        expect("conversion source",s.lesson_buff,initial-2);
        expect("fixed bonus",s.parameter_buff_additive_fix,2);
        expect("timer grant",s.parameter_buff_remaining,5);
        step(c,0,1);
        expect("after conversion and decay",s.parameter_buff_remaining,initial==2?4:7);
        expect("following item effect",s.lesson_buff,initial-1);
    });
    scenario("empty good condition",[&](Json& row,auto expect){
        lead(row,"p_card-01-ido-3_151");
        row["playableValueAddCount"]=1;
        row["statusList"]=Json::array({Json{{"class","LessonBuffAdditiveFixStatusEffect"},{"value",2},{"turn",2}}});
        item(row,"pitem_00-2-016-1","enchant-p_item_effect_00-2-016-1-enc01",2);
        Position p(row);
        step(p.core.get(),0,0);
        const auto& s=p.core->g.st;
        expect("no fixed bonus",s.lesson_buff,0);
        expect("item untouched",s.n_tes?s.tes[0].spent_total:-1,0);
    });
    // 光り輝く道しるべ spends five Review and grants three. A balance
    // of six preserves the old instance, a balance of five replaces it.
    for(int initial:{5,6})scenario("spend from "+to_string(initial)+" Review",[&](Json& row,auto expect){
        row["planType"]=2;
        lead(row,"p_card-02-ido-3_203");
        row["currentTurnStartStatusList"]=Json::array({"Review:"+to_string(initial)});
        row["statusList"]=Json::array({Json{{"class","ReviewStatusEffect"},{"turn",initial},
            {"iconValue",initial},{"isPassingTurnStart",true}}});
        Position p(row);
        auto c=p.core.get();
        step(c,0,0);
        const auto& s=c->g.st;
        expect("review after card",s.review,initial-2);
        expect("another play available",s.playable,1);
        auto fresh=row;
        fresh["hand"]={2,3};fresh["lost"]={1};
        fresh["examCardPlayCount"]=1;fresh["turnCardPlayCount"]=1;
        fresh["isTurnCardPlayEnd"]=true;fresh["playableValueAddCount"]=1;
        fresh["reviewConsumptionSumCount"]=s.review_consumption_sum;
        fresh["statusList"]=Json::array({Json{{"class","ReviewStatusEffect"},{"turn",s.review},
            {"iconValue",s.review},{"isPassingTurnStart",initial>5}}});
        Position restored(fresh);
        step(c,2,0);
        step(restored.core.get(),2,0);
        const auto& r=restored.core->g.st;
        expect("continuous next Review",s.review,3);
        expect("restored next Review",r.review,3);
        expect("continuous consumed",s.review_consumption_sum,initial);
        expect("restored consumed",r.review_consumption_sum,initial);
    });
    for(bool opening:{false,true})scenario(opening?"legacy opening":"legacy fresh",[&](Json& row,auto expect){
        row["planType"]=2;
        row["statusList"]=Json::array({Json{{"class","ReviewStatusEffect"},{"value",3}}});
        row["currentTurnStartStatusList"]=opening?Json::array({"Review:3"}):Json::array();
        Position p(row);
        step(p.core.get(),2,0);
        expect("old snapshot decay",p.core->g.st.review,opening?2:3);
    });
    scenario("two mental plays",[&](Json& row,auto expect){
        lead(row,"p_card-01-sup-3_254");
        row["cards"]["4"]["id"]="p_card-01-men-2_104";
        row["cards"]["8"]["id"]="p_card-01-men-2_098";
        Position p(row);
        auto c=p.core.get();
        for(int instance:{1,4,8}){
            const int slot=zfind(c,Z_HAND,p.slots.at(instance));
            if(slot<0)throw Error("Missing mental card "+to_string(instance));
            step(c,0,slot);
        }
        expect("focus",c->g.st.lesson_buff,10);
        expect("two layers",c->g.st.lesson_buff_multiple_layers.n,2);
        expect("base ten",calculate_adding_parameter(c,10,0,0.0),36);
    });
    // Different durations can end on the same turn and show the same
    // remaining turns later. Both states must preserve per-instance rounding.
    for(const string kind:{"LessonBuff","Review"})for(int turn:{3,4})scenario(kind+" turn "+to_string(turn),[&](Json& row,auto expect){
        const bool focus=kind=="LessonBuff";
        row["turn"]=turn;
        row["planType"]=focus?1:2;
        row["statusList"]=Json::array({
            Json{{"class",kind+"StatusEffect"},{"value",10},{"isPassingTurnStart",true}},
            Json{{"class",kind+"MultipleStatusEffect"},{"turn",6-turn},{"value",200},{"isPassingTurnStart",true}},
            Json{{"class",kind+"MultipleStatusEffect"},{"turn",2},{"value",100},{"isPassingTurnStart",turn==4}}});
        if(focus)row["statusList"].push_back({{"class","ParameterBuffStatusEffect"},{"turn",5}});
        Position p(row);
        auto c=p.core.get();
        const auto& s=c->g.st;
        const auto& layers=focus?s.lesson_buff_multiple_layers:s.review_multiple_layers;
        expect("snapshot layers",layers.n,2);
        expect("separate rounding",ceil_f32(f32_mul(focus?s.lesson_buff_multiple:s.review_multiple,10.)),14);
        if(focus)expect("base ten",calculate_adding_parameter(c,10,0,0.0),36);
        for(int i=turn;i<6;++i)step(c,2,0);
        expect("expired together",layers.n,0);
    });
    return {{"scenarios",scenarios},{"assertions",tests.size()-before}};
}
} // namespace ExamMobile
