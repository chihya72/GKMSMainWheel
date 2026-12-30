#pragma once

namespace ExamMobile {
// Synthetic snapshots of 結果としての今+. The first-play link is Encore,
// while the seven-point recovery runs on every successful effect repetition.
inline Json CheckOnce(const Json& data,Json& tests){
    const string card="p_card-03-ido-3_209";
    const string enchant="enchant-"+card+"-enc01";
    const auto before=tests.size();
    int scenarios=0;
    string label;
    auto scenario=[&](const string& name,auto run){
        label="once "+name;
        ++scenarios;
        try{run();}
        catch(const std::exception& e){tests.push_back({{"case",label},{"ok",false},{"error",e.what()}});}
    };
    auto expect=[&](const string& name,int64_t got,int64_t want){
        tests.push_back({{"case",label+" "+name},{"table","cards"},{"id",card+"/1"},
            {"actual",got},{"expected",want},{"ok",got==want}});
    };
    auto snapshot=[&](int seen){
        Json row=data.at("tops").at(1);
        for(auto key:{"settingId","refineMissions","refineSectionNumber","auditionNpcDataList"})row.erase(key);
        row.update({{"mode","Tower"},{"turn",2},{"planType",3},{"examCardPlayCount",3},{"turnCardPlayCount",0},
            {"stamina",20},{"maxStamina",50},{"block",0},{"playableValueAddCount",1},
            {"fullPowerPointGetSumCount",11},{"hand",{1,2}},{"deck",{3}},{"cards",Json::object()},
            {"statusList",Json::array({Json{{"class","FullPowerPointStatusEffect"},{"value",4}}})}});
        for(auto key:{"grave","lost","remove","hold","currentTurnHandCardList"})row[key]=Json::array();
        row["cards"]["1"]={{"id",card},{"up",1}};
        if(seen>=0)row["cards"]["1"]["playCount"]=seen;
        for(int i:{2,3})row["cards"][to_string(i)]={{"id","p_card-00-act-0_001"},{"up",0}};
        for(int i:{1,2}){
            auto& c=row["cards"][to_string(i)];
            row["currentTurnHandCardList"].push_back({{"id",c.at("id")},{"upgradeCount",c.at("up")}});
        }
        return row;
    };
    auto active=[&](const Position& p,const Core& c,int slot){
        const auto& st=c.g.st;
        const int id=p.db.id(enchant);
        if(c.unsup||id<0)throw Error("unresolved Encore");
        int n=0;
        for(int i=0;i<st.n_tes;++i){
            const auto& t=st.tes[i];
            if(t.is_encore&&t.enchant_id==id&&t.owner_card==slot)++n;
        }
        return n;
    };
    for(int seen:{-1,0,1,3})scenario("manual count "+to_string(seen),[&]{
        auto row=snapshot(seen);
        Position p(row);auto c=p.core.get();const int slot=p.slots.at(1);
        expect("restored",has_slot(c->played_slots,slot),seen>0);
        if(session_step(c,0,0)||c->unsup)throw Error("manual play failed");
        expect("play counted",c->g.st.play_count,4);
        expect("used",has_slot(c->played_slots,slot),1);
        expect("recovery",c->g.st.stamina,27);
        expect("installed",active(p,*c,slot),seen<=0);
    });
    for(int seen:{0,1})scenario("forced repeat count "+to_string(seen),[&]{
        auto row=snapshot(seen);
        row["statusList"].push_back({{"class","PlayCountBuffStatusEffect"},
            {"searchId","p_card_search-n-r-sr-ssr-playing"},{"playCount",1},{"count",1}});
        Position p(row);auto c=p.core.get();const int slot=p.slots.at(1);
        force_play(c,slot,0);
        expect("one play",c->g.st.play_count,4);
        expect("twice recovered",c->g.st.stamina,34);
        expect("no point cost",c->g.st.full_power_point,4);
        expect("installations",active(p,*c,slot),!seen);
    });
    scenario("rejected paid command preserves first play",[&]{
        auto row=snapshot(0);row["statusList"][0]["value"]=1;
        Position p(row);auto c=p.core.get();const int slot=p.slots.at(1);
        c->g.cards[slot].force_pays_cost=1;
        force_play(c,slot,0);
        expect("not counted",c->g.st.play_count,3);
        expect("unused",has_slot(c->played_slots,slot),0);
        expect("still held",zfind(c,Z_HAND,slot)>=0,1);
        force_play(c,slot,0);
        expect("free follow-up installs",active(p,*c,slot),1);
    });
    scenario("synthetic replay after failed effect condition",[&]{
        auto row=snapshot(0);row["fullPowerPointGetSumCount"]=9;
        Position p(row);auto c=p.core.get();const int slot=p.slots.at(1);
        force_play(c,slot,0);
        expect("counted despite failed condition",c->g.st.play_count,4);
        expect("no recovery",c->g.st.stamina,20);
        expect("no installation",active(p,*c,slot),0);
        auto branch=std::make_unique<Core>();
        core_copy(branch.get(),c);
        expect("history copied",has_slot(branch->played_slots,slot),1);
        branch->g.st.full_power_point_sum=11;
        force_play(branch.get(),slot,0);
        expect("ordinary effects enabled",branch->g.st.stamina,27);
        expect("no second chance",active(p,*branch,slot),0);
        expect("original unchanged",c->g.st.play_count,4);
    });
    auto existing=[&](){
        return Json{{"class","TriggerEffectStatusEffect"},{"statusEnchantId",enchant},
            {"isEncoreEnchant",true},{"isCountLimited",true},{"count",1},
            {"limitCountInTurn",1},{"limitCountInTurnRemain",1}};
    };
    scenario("legacy Encore owner",[&]{
        auto row=snapshot(-1);auto old=existing();old["triggerCardNumber"]=1;
        row["statusList"].push_back(old);
        row["hand"]={2};row["lost"]={1};row["currentTurnHandCardList"].erase(0);
        Position p(row);auto c=p.core.get();const int slot=p.slots.at(1);
        expect("owner restored",has_slot(c->played_slots,slot),1);
        dispatch(c,27,0,0,1000);
        drain_force_plays(c,1);
        expect("replayed",c->g.st.play_count,4);
        expect("no replacement",active(p,*c,slot),1);
        expect("spent",c->g.st.tes[0].spent_total,1);
    });
    scenario("synthetic independent copies",[&]{
        auto row=snapshot(-1);auto old=existing();old["triggerCardNumber"]=2;
        row["statusList"].push_back(old);
        row["cards"]["2"]=row["cards"]["1"];
        row["currentTurnHandCardList"][1]=row["currentTurnHandCardList"][0];
        Position p(row);auto c=p.core.get();
        expect("first instance unused",has_slot(c->played_slots,p.slots.at(1)),0);
        expect("second instance used",has_slot(c->played_slots,p.slots.at(2)),1);
        if(session_step(c,0,0)||c->unsup)throw Error("first instance play failed");
        expect("own installation",active(p,*c,p.slots.at(1)),1);
        expect("prior owner unchanged",active(p,*c,p.slots.at(2)),1);
    });
    scenario("legacy unknown owner",[&]{
        auto row=snapshot(-1);row["statusList"].push_back(existing());
        Position p(row);auto c=p.core.get();
        expect("no inferred play without an owner",has_slot(c->played_slots,p.slots.at(1)),0);
        if(session_step(c,0,0)||c->unsup)throw Error("unbound owner play failed");
        expect("new owner",active(p,*c,p.slots.at(1)),1);
    });
    return {{"scenarios",scenarios},{"assertions",tests.size()-before}};
}
} // namespace ExamMobile
