#pragma once

namespace ExamMobile {
// Synthetic positions using the native solver pack. The two Tower cases
// count both actual healing calls and charges spent on card movement.
inline Json CheckRedirect(const Json& data, Json& tests) {
    const auto before = tests.size();
    const string neo = "p_card-03-ido-3_193", expert = "p_card-03-men-100_015";
    const string basic = "p_card-00-act-0_001", response = "p_card-03-men-0_050";
    const string item = "pitem_tower_001-exam_full_power-1-stage_010";
    const string flagId = "enchant-p_item_effect_tower_001-exam_full_power-1-stage_010-enc01";
    int force = 0, lost = 0;
    auto scenario = [&](bool movement, const string& name, auto run) {
        if (movement) ++lost; else ++force;
        const string label = (movement ? "P0-02 " : "P0-01 ") + name;
        auto expect = [&](const string& part, int64_t actual, int64_t expected) {
            tests.push_back({{"case",label+" "+part},{"actual",actual},{"expected",expected},{"ok",actual==expected}});
        };
        try { run(expect); }
        catch (const std::exception& e) {
            tests.push_back({{"case",label},{"error",e.what()},{"ok",false}});
        }
    };
    auto snapshot = [&](const string& lead, const string& target, bool tower = false) {
        Json row = data.at("tops").at(1);
        for (auto key : {"refineMissions","refineSectionNumber","auditionNpcDataList","settingId"}) row.erase(key);
        row.update(Json{{"mode","Tower"},{"planType",3},{"turn",5},{"limitTurn",6},
            {"turnTargetStatusParameterTypeList",{1,2,3,2,1,3}},{"vocalBonusPermil",1000},
            {"stamina",10},{"maxStamina",40},{"block",0},{"judgeParameter",0},
            {"stanceChangeCount",4},{"directStanceChangeCount",4},{"examCardPlayCount",4},
            {"hand",{1}},{"deck",{2}},{"cards",Json::object()},{"currentTurnHandCardList",Json::array()}});
        row["cards"]["1"] = {{"id",lead},{"up",0}};
        row["cards"]["2"] = {{"id",target},{"up",0}};
        row["currentTurnHandCardList"].push_back({{"id",lead},{"upgradeCount",0}});
        if (tower) {
            row["itemList"] = Json::array({Json{{"id",item},{"fireCount",0},{"fireLimit",0}}});
            row["statusList"].push_back({{"class","TriggerEffectStatusEffect"},{"triggerItemId",item},
                {"statusEnchantId",flagId},{"isItemDirectEnchant",true}});
        }
        return row;
    };
    auto play = [](Core* c) {
        if (session_step(c,0,0) || c->unsup) throw Error("Manual play failed");
    };
    auto move = [](Position& p, const string& id) {
        auto c = p.core.get();
        const auto e = eff_ptr(c,p.db.id(id));
        if (!e) throw Error("Missing effect "+id);
        apply_effect(c,e,1000);
        if (c->unsup) throw Error("Move failed "+id);
    };
    scenario(false,"NEO deck and grave",[&](auto expect) {
        auto row = snapshot(neo,expert);
        row["grave"] = {3}; row["hold"] = {4};
        row["cards"]["3"] = {{"id",basic},{"up",0}};
        row["cards"]["4"] = {{"id","p_card-00-act-0_002"},{"up",0}};
        Position p(row);
        int branches = 0;
        const bool complete = visitSelections(*p.core,0,0,16,[]{return true;},[&](const Core& c,const BindLog& log) {
            ++branches;
            const auto& s = log.selects[0];
            expect("candidates",s.n_cand,1);
            expect("legal candidate",s.n_cand ? s.cand[0].n : -1,3);
            expect("picked",s.n_picked==1 ? s.picked[0].n : -1,3);
            expect("plays",c.g.st.play_count-4,2);
            expect("Expert still in deck",zfind(&c,Z_DECK,p.slots.at(2))>=0,1);
            expect("untouched hold",zfind(&c,Z_HOLD,p.slots.at(4))>=0,1);
            expect("two basic hits",c.g.st.score,18);
        });
        expect("enumeration",complete,1);
        expect("branches",branches,1);
    });
    scenario(false,"NEO no eligible target",[&](auto expect) {
        auto row = snapshot(neo,expert);
        Position p(row);
        auto c = p.core.get();
        play(c);
        expect("only NEO",c->g.st.play_count-4,1);
        expect("deck retained",zlen(c,Z_DECK),1);
        expect("repeat retained",c->g.st.n_effect_play_count_buffs,1);
    });
    scenario(false,"paid search",[&](auto expect) {
        auto row = snapshot(basic,neo);
        const string source = "p_card-03-ido-100_038";
        row["lost"] = {3};
        row["cards"]["3"] = {{"id",source},{"up",0}};
        row["idolStatusType"] = GK_STANCE_FULL_POWER;
        row["idolStatusStep"] = 1;
        row["statusList"].push_back({{"class","TriggerEffectStatusEffect"},{"statusEnchantId","enchant-"+source+"-enc01"},
            {"triggerCardNumber",3},{"triggerCardId",source},{"isCountLimited",true},{"count",1}});
        Position p(row);
        auto c = p.core.get();
        auto log = std::make_unique<BindLog>();
        c->blog = log.get();
        c->g.st._in_turn_start = 1;
        dispatch(c,4,0,0,1000);
        if (c->unsup || log->overflow || log->n_selects!=1) throw Error("Missing paid search");
        const auto& s = log->selects[0];
        expect("paid candidates",s.n_cand,1);
        expect("paid selection",s.n_picked==1 ? s.picked[0].n : -1,1);
        drain_force_plays(c,1);
        if (c->unsup) throw Error("Paid play failed");
        expect("NEO excluded",zfind(c,Z_DECK,p.slots.at(2))>=0,1);
        expect("basic paid",c->g.st.stamina,6);
    });
    scenario(false,"Expert all held cards",[&](auto expect) {
        auto row = snapshot(expert,neo);
        row["deck"] = Json::array(); row["hold"] = {2,3};
        row["cards"]["3"] = {{"id",basic},{"up",0}};
        Position p(row);
        auto c = p.core.get();
        play(c);
        expect("two plays",c->g.st.play_count-4,2);
        expect("NEO retained",zfind(c,Z_HOLD,p.slots.at(2))>=0,1);
        expect("basic played",zfind(c,Z_GRAVE,p.slots.at(3))>=0,1);
    });
    scenario(false,"ordinary movement",[&](auto expect) {
        auto row = snapshot(basic,neo);
        Position p(row);
        move(p,"e_effect-exam_card_move-p_card_search-deck_grave-hold-select-1_1");
        expect("NEO can still move",zfind(p.core.get(),Z_HOLD,p.slots.at(2))>=0,1);
    });

    auto checkLoss = [&](Position& p, int count, int hp, auto expect) {
        const auto c = p.core.get();
        if (c->unsup || !c->g.st.n_tes || c->g.st.tes[0].enchant_id!=p.db.id(flagId))
            throw Error("Missing Lost trigger");
        expect("charges",c->g.st.tes[0].spent_total,count);
        expect("stamina",c->g.st.stamina,hp);
        uint64_t pending = 0;
        for (int w=0; w<GKMS_MAX_CARDS/64; ++w) pending |= c->lost_told.word[w] | c->lost_by_enchant.word[w];
        expect("notification scope closed",pending!=0,0);
    };
    for (int count : {1,2}) scenario(true,"NEO Lost count "+to_string(count),[&](auto expect) {
        auto row = snapshot(neo,count==1 ? basic : response,true);
        Position p(row);
        auto c = p.core.get();
        auto log = std::make_unique<BindLog>();
        std::array<BindTrace,128> trace{};
        log->trace = trace.data(); log->trace_cap = int(trace.size()); c->blog = log.get();
        play(c);
        if (log->trace_overflow || log->overflow) throw Error("Truncated movement trace");
        const int heal = p.db.id("e_effect-exam_stamina_recover_fix-0005");
        int calls = 0;
        for (int i=0; i<log->trace_n; ++i) calls += trace[i].effect==heal && trace[i].source==p.db.id(flagId);
        expect("heal calls",calls,count);
        expect("Lost size",zlen(c,Z_LOST),count);
        expect("plays",c->g.st.play_count-4,2);
        checkLoss(p,count,10+5*count,expect);
    });
    scenario(true,"manual only",[&](auto expect) {
        auto row = snapshot(response,basic,true);
        row["playableValueAddCount"] = 1;
        Position p(row);
        play(p.core.get());
        checkLoss(p,1,13,expect); // Pay 2 before recovering 5.
    });
    scenario(true,"two entries by the same card",[&](auto expect) {
        auto row = snapshot(basic,"p_card-00-acc-0_002",true);
        Position p(row);
        auto c = p.core.get();
        const auto hand = zone_mask(c,0), grave = zone_mask(c,1), startLost = zone_mask(c,2);
        const string remove = "e_effect-exam_card_move-p_card_search-deck_grave-p_card-00-acc-0_002-lost-random-1_1";
        move(p,remove);
        expect("first entry",c->g.st.stamina,15);
        move(p,"e_effect-exam_card_move-p_card_search-lost-deck_last-all-0_0");
        expect("left Lost",zlen(c,Z_LOST),0);
        move(p,remove);
        dispatch_card_moves(c,hand,grave,startLost,1000);
        expect("same instance",zfind(c,Z_LOST,p.slots.at(2))>=0,1);
        checkLoss(p,2,20,expect);
    });
    scenario(true,"Encore replay from Lost",[&](auto expect) {
        const string owner = "p_card-03-ido-3_209";
        auto row = snapshot(basic,owner,true);
        row["deck"] = Json::array(); row["lost"] = {2}; row["fullPowerPointGetSumCount"] = 12;
        row["cards"]["2"]["playCount"] = 1;
        row["statusList"].push_back({{"class","TriggerEffectStatusEffect"},{"statusEnchantId","enchant-"+owner+"-enc01"},
            {"triggerCardNumber",2},{"triggerCardId",owner},{"isEncoreEnchant",true},{"isCountLimited",true},
            {"count",1},{"limitCountInTurn",1},{"limitCountInTurnRemain",1}});
        Position p(row);
        auto c = p.core.get();
        dispatch(c,27,0,0,1000);
        drain_force_plays(c,1);
        expect("one replay",c->g.st.play_count-4,1);
        expect("returned to Lost",zfind(c,Z_LOST,p.slots.at(2))>=0,1);
        checkLoss(p,1,19,expect); // Owner recovers 4, Tower flag recovers 5.
    });
    return {{"assertions",tests.size()-before},{"scenarios",force+lost},{"force",force},{"lost",lost}};
}
} // namespace ExamMobile
