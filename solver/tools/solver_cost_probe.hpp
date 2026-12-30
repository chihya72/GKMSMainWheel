#pragma once

namespace ExamMobile {
inline Json CheckCosts(const Json& data, Json& tests) {
    const auto before = tests.size();
    int scenarios = 0;
    auto scenario = [&](const string& name, auto run) {
        ++scenarios;
        auto expect = [&](const string& field, int64_t actual, int64_t expected) {
            tests.push_back({{"case","Cost "+name+" "+field},{"actual",actual},
                             {"expected",expected},{"ok",actual==expected}});
        };
        try { run(expect); }
        catch (const std::exception& e) {
            tests.push_back({{"case","Cost "+name},{"error",e.what()},{"ok",false}});
        }
    };
    Json base = data.at("tops").at(1);
    for (auto key : {"refineMissions","refineSectionNumber","auditionNpcDataList","settingId"})
        base.erase(key);
    base["hand"] = {1,2,3};
    base["deck"] = {4,5,6,7,8,9,10};
    base["currentTurnHandCardList"].erase(3);
    base["maxStamina"] = 38;
    base["statusList"] = Json::array();

    // Isolate the +1 fixed surcharge and 2 starting block of pitem_01-2-048-challenge.
    // The upgraded mental card grants 10 block after payment.
    auto penetration = [&](const string& name, int hp, int customize, int extra, int expectedCost) {
        scenario(name, [&](auto expect) {
            auto row = base;
            row["mode"] = "Lesson";
            row["turn"] = 1;
            row["stamina"] = hp;
            row["block"] = 2;
            const string id = "p_card-00-sup-3_161";
            row["cards"]["1"] = {{"id",id},{"up",1},{"customizeCountList",{customize}},
                {"produceCardCustomizeIdList",{"p_card_custom-wrapper-p_card-00-sup-3_161-a-01"}}};
            row["currentTurnHandCardList"][0] = {{"id",id},{"upgradeCount",1},{"customizeCountList",{customize}}};
            if (extra) row["statusList"].push_back({{"class","StaminaConsumptionAddFixStatusEffect"},
                {"value",extra},{"isTurnLimited",false},
                {"fromExamEffectId","e_effect-exam_stamina_consumption_add_fix-0001-inf"}});
            Position p(row);
            auto c = p.core.get();
            auto& st = c->g.st;
            const int slot = p.slots.at(1);
            const auto r = refresh_card(c,slot);
            if (c->unsup) throw Error("cannot resolve cost customization");
            expect("raw penetration",rrow(c,r)->force,1);
            expect("penetration discount",r->cost_pen_reduce,customize);
            expect("surcharge",st.stamina_consumption_add_fix,extra);
            const bool legal = can_play(c,slot);
            expect("eligibility",legal,hp>=expectedCost);
            if (c->unsup) throw Error("cannot check penetrating card");
            if (!legal) return;
            session_play(c,0); // Observe payment before turn-end recovery.
            if (c->unsup) throw Error("cannot play penetrating card");
            expect("stamina",st.stamina,hp-expectedCost);
            expect("turn stamina spent",st.turn_consumed_stamina,expectedCost);
            expect("block spent",st.block_consumption_sum,0);
            expect("block",st.block,12);
        });
    };
    penetration("base plus surcharge",20,0,1,2);
    penetration("reduced to zero",20,1,0,0);
    penetration("zero plus surcharge",20,1,1,1);
    penetration("block cannot pay surcharge",0,1,1,1);

    // p_exam_gimmick-tower_001-exam_lesson_buff-0001-stage_017 applies Panic on turn 10.
    // Both cards are affordable even at their temporary costs. Check consumption separately.
    scenario("panic and next card free", [&](auto expect) {
        auto row = base;
        row["mode"] = "Tower";
        row["turn"] = 10;
        row["limitTurn"] = 20;
        row["turnTargetStatusParameterTypeList"] = std::vector<int>(20,1);
        row["stamina"] = 20;
        row["block"] = 0;
        row["statusList"].push_back({{"class","PanicStatusEffect"},{"turn",4},
                                     {"isTurnLimited",true},{"isPassingTurnStart",true}});
        auto panic = [&](int n, const string& id, int up, int cost) {
            row["cards"][to_string(n)] = {{"id",id},{"up",up},{"hasPanicStaminaFix",true},
                                           {"panicStaminaFix",cost},{"panicStaminaUntilTurn",10}};
            row["currentTurnHandCardList"][n-1] = {{"id",id},{"upgradeCount",up}};
        };
        panic(1,"p_card-00-sup-3_158",1,2);
        panic(2,"p_card-00-act-0_001",0,7);
        panic(3,"p_card-00-act-0_002",0,4);
        Position p(row);
        auto c = p.core.get();
        auto& st = c->g.st;
        auto charges = [&]() -> int64_t {
            return st.n_play_card_cost_changes ? st.play_card_cost_changes[0].remaining : 0;
        };
        auto play = [&](int n) {
            const int slot = p.slots.at(n);
            const int index = zfind(c,Z_HAND,slot);
            refresh_card(c,slot);
            if (index < 0 || c->unsup || !can_play(c,slot)) throw Error("cannot play panic card "+to_string(n));
            if (n == 2) expect("eligibility preserves charge",charges(),1);
            session_play(c,index);
            if (c->unsup) throw Error("unsupported panic card "+to_string(n));
        };
        play(1);
        expect("first temporary cost",st.stamina,18);
        expect("free play granted",charges(),1);
        expect("second temporary cost",c->g.cards[p.slots.at(2)].panic_stamina_fix,7);
        play(2);
        expect("second play stamina",st.stamina,18);
        expect("turn stamina spent",st.turn_consumed_stamina,2);
        expect("charge consumed",charges(),0);
    });
    return {{"scenarios",scenarios},{"assertions",tests.size()-before}};
}
} // namespace ExamMobile
