#pragma once

namespace ExamMobile {
// All snapshots are artificial. Tests combining separate idol-specific sources
// are synthetic mechanics checks and make no claim about roster eligibility.
inline Json CheckForced(const Json& data, Json& tests) {
    const string basic="p_card-00-act-0_001", asari="p_card-02-ido-3_192";
    const string neo="p_card-03-ido-3_193", restricted="p_card-03-ido-3_197";
    const string stamina="p_card-03-ido-3_206", points="p_card-03-ido-3_209";
    const string paidSource="p_card-03-ido-100_038";
    const string bank="enchant-pitem_00-3-019-0-enc01";
    const string freeId="e_effect-exam_force_play_card_search-p_card_search-deck_grave-select-1_1";
    const string paidId="e_effect-exam_force_play_card_search_with_cost-p_card_search-not_lost-select-1_1";
    const string selfId="e_effect-exam_force_play_card_search-p_card_search-target_is_self-exam_status_enchant_encore-all-1_1";
    const auto before=tests.size();
    const auto seed=num(data.at("rows").at(0),"seed",2026);
    int scenarios=0,synthetic=0,paid=0,freePlays=0,replays=0;
    string label;
    auto scenario=[&](const string& name,bool mixed,auto run){
        label=string("forced ")+(mixed?"synthetic ":"")+name;
        ++scenarios;
        if(mixed)++synthetic;
        try { run(); }
        catch(const std::exception& e){tests.push_back({{"case",label},{"error",e.what()},{"ok",false}});}
    };
    auto expect=[&](const string& name,int64_t got,int64_t want,const string& table="",const string& id=""){
        Json t{{"case",label+" "+name},{"actual",got},{"expected",want},{"ok",got==want}};
        if(!table.empty()){t["table"]=table;t["id"]=id;}
        tests.push_back(std::move(t));
    };
    auto snapshot=[&](const string& lead,const string& target){
        Json row={{"mode","Tower"},{"planType",lead==asari?2:3},{"turn",2},{"limitTurn",4},
            {"turnTargetStatusParameterTypeList",{1,1,1,1}},{"currentParameterType",1},
            {"seed",seed},{"random",seed},{"vocalBonusPermil",1000},{"danceBonusPermil",1000},
            {"visualBonusPermil",1000},{"judgeParameter",0},{"stamina",24},{"maxStamina",30},
            {"examCardPlayCount",0},{"turnCardPlayCount",0},{"isTurnCardPlayEnd",false},
            {"playableValueAddCount",0},{"hand",{1}},{"deck",{2}},{"fullPowerPointGetSumCount",12}};
        for(auto key:{"hold","grave","lost","remove","itemList","drinkList","statusList","currentTurnStartStatusList"})
            row[key]=Json::array();
        row["cards"]["1"]={{"id",lead},{"up",0}};
        row["cards"]["2"]={{"id",target},{"up",0}};
        row["currentTurnHandCardList"]=Json::array({Json{{"id",lead},{"upgradeCount",0}}});
        return row;
    };
    auto encore=[](const string& id){return "enchant-"+id+"-enc01";};
    auto status=[&](Position& p,const string& id)->const TES& {
        auto& st=p.core->g.st;
        const int key=p.db.id(id);
        if(key<0)throw Error("unknown enchant "+id);
        const TES* found=nullptr;
        for(int i=0;i<st.n_tes;++i)if(st.tes[i].enchant_id==key){
            if(found)throw Error("duplicate enchant "+id);
            found=&st.tes[i];
        }
        if(!found)throw Error("missing enchant "+id);
        return *found;
    };
    auto checkEncore=[&](Position& p,const string& card,int left){
        const auto& t=status(p,encore(card));
        expect("owner",t.owner_card,p.slots.at(2),"enchants",encore(card));
        expect("remaining",t.limit_count-t.spent_total,left);
        expect("turn cap",t.limit_count_in_turn,1);
    };
    auto manual=[&](Position& p){
        ++freePlays;
        auto c=p.core.get();
        if(session_step(c,0,0)||c->unsup)throw Error("manual play failed");
        expect("outer and nested plays",c->g.st.play_count,2,"effects",freeId);
        expect("no pending plays",c->g.st.n_force,0);
        expect("free play stamina",c->g.st.stamina,24);
    };

    scenario("single remaining P-item charge",true,[&]{
        auto row=snapshot(asari,basic);
        row["itemList"].push_back({{"id","pitem_00-3-019-0"},{"fireCount",0},{"fireLimit",0}});
        row["statusList"].push_back({{"class","ReviewStatusEffect"},{"value",6}});
        row["statusList"].push_back({{"class","TriggerEffectStatusEffect"},{"statusEnchantId",bank},
            {"triggerItemId","pitem_00-3-019-0"},{"isItemDirectEnchant",true},{"isCountLimited",true},{"count",1}});
        Position p(row);manual(p);
        const auto& st=p.core->g.st;
        expect("review",st.review,9,"effects","e_effect-exam_review-0003");
        expect("playable",st.playable,2);
        expect("charged once",status(p,bank).spent_total,1,"enchants",bank);
        expect("equipment counter",map_get(&st.trigger_effect_spent_totals,p.db.id(bank),-1),1);
    });
    scenario("first free use installs Encore once",true,[&]{
        auto row=snapshot(neo,stamina);
        Position p(row);manual(p);
        checkEncore(p,stamina,3);
        expect("repeated normal effect",p.core->g.st.full_power_point,2);
        expect("repeat consumed",p.core->g.st.n_effect_play_count_buffs,0);
    });
    scenario("free use fails play condition",true,[&]{
        auto row=snapshot(neo,restricted);
        Position p(row);manual(p);
        expect("no block gained",p.core->g.st.block,0);
        expect("no Encore installed",p.core->g.st.n_tes,0);
        expect("repeat retained",p.core->g.st.n_effect_play_count_buffs,1);
    });
    scenario("self replay from lost",false,[&]{
        ++replays;
        auto row=snapshot(basic,points);
        row["deck"]=Json::array();row["lost"]={2};
        row["statusList"].push_back({{"class","TriggerEffectStatusEffect"},{"statusEnchantId",encore(points)},
            {"triggerCardNumber",2},{"triggerCardId",points},{"isEncoreEnchant",true},{"isCountLimited",true},
            {"count",1},{"limitCountInTurn",1},{"limitCountInTurnRemain",1}});
        Position p(row);auto c=p.core.get();
        dispatch(c,27,0,0,1000);
        expect("queued self",c->g.st.n_force,1,"effects",selfId);
        drain_force_plays(c,1);
        dispatch(c,27,0,0,1000);
        if(c->unsup)throw Error("replay failed");
        expect("replayed once",c->g.st.play_count,1);
        expect("no requeue",c->g.st.n_force,0);
        expect("returned to lost",zfind(c,Z_LOST,p.slots.at(2))>=0,1);
        expect("recovery",c->g.st.stamina,28);
        checkEncore(p,points,0);
    });

    // One non-lost target. An actual full-power start trigger queues effect 187.
    auto paidCase=[&](const string& name,const string& target,int hp,int fpp,bool valid){
        scenario(name,true,[&]{
            ++paid;
            auto row=snapshot(target,paidSource);
            row["deck"]=Json::array();row["lost"]={2};
            row["stamina"]=hp;row["idolStatusType"]=GK_STANCE_FULL_POWER;row["idolStatusStep"]=1;
            row["statusList"].push_back({{"class","FullPowerPointStatusEffect"},{"value",fpp}});
            row["statusList"].push_back({{"class","TriggerEffectStatusEffect"},{"statusEnchantId",encore(paidSource)},
                {"triggerCardNumber",2},{"triggerCardId",paidSource},{"isCountLimited",true},{"count",1}});
            Position p(row);auto c=p.core.get();auto& st=c->g.st;
            st._in_turn_start=1;
            dispatch(c,4,0,0,1000);
            expect("queued",st.n_force,1,"effects",paidId);
            if(st.n_force!=1||c->unsup)throw Error("paid trigger failed");
            expect("queued owner",st.force[0],p.slots.at(1));
            drain_force_plays(c,1);
            if(c->unsup)throw Error("paid play failed");
            expect("plays",st.play_count,valid?1:0,"cards",target+"/0");
            expect("still in hand",zfind(c,Z_HAND,p.slots.at(1))>=0,!valid);
            expect("moved to lost",zfind(c,Z_LOST,p.slots.at(1))>=0,valid);
            expect("stamina",st.stamina,hp+(valid?(target==points?4:-7):0));
            expect("points",st.full_power_point,fpp+(valid?(target==points?-2:1):0));
            expect("manual plays",st.playable,1+(valid&&target==stamina));
            if(valid){
                const auto& t=status(p,encore(target));
                expect("Encore installed on target",t.owner_card,p.slots.at(1),"enchants",encore(target));
                expect("available uses",t.limit_count-t.spent_total,target==points?1:3);
            } else expect("no extra enchant",st.n_tes,1);
        });
    };
    paidCase("short one point",points,20,1,false);
    paidCase("exact point cost",points,20,2,true);
    paidCase("short one stamina",stamina,6,0,false);
    paidCase("exact stamina cost",stamina,7,0,true);
    paidCase("unmet preservation history",restricted,24,0,false);
    return {{"scenarios",scenarios},{"assertions",tests.size()-before},{"synthetic",synthetic},
            {"paid",paid},{"free",freePlays},{"replays",replays}};
}
} // namespace ExamMobile
