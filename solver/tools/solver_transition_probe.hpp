#pragma once

namespace ExamMobile {
// Cross a real session boundary so status expiry, automatic full power,
// trigger spending and per-attribute accounting are exercised together.
inline Json CheckTransitions(const Json& data, Json& tests) {
    const auto before = tests.size();
    int scenarios = 0;
    auto base = data.at("tops").at(1);
    for (auto key : {"settingId","refineMissions","refineSectionNumber","auditionNpcDataList"})
        base.erase(key);
    base.update(Json{{"mode","Tower"},{"planType",3},{"turn",1},{"limitTurn",4},
        {"turnTargetStatusParameterTypeList",{1,2,3,1}},{"currentParameterType",1},
        {"vocalBonusPermil",1000},{"danceBonusPermil",1000},{"visualBonusPermil",1200},
        {"currentTurnTotalConsumeStamina",0},{"fullPowerPointGetSumCount",20},
        {"directStanceChangeCount",0}});
    const string blockItem = "pitem_03-3-338-0";
    const string scoreItem = "pitem_03-0-007-0-009";
    auto snapshot = [&](const string& item) {
        auto row = base;
        const string enchant = "enchant-p_item_effect" + item.substr(5) + "-enc01";
        row["block"] = item == blockItem ? 0 : 30;
        row["itemList"] = Json::array({Json{{"id",item},{"fireLimit",0},{"fireCount",0}}});
        row["statusList"] = Json::array({
            Json{{"class","TriggerEffectStatusEffect"},{"statusEnchantId",enchant},{"triggerItemId",item},
                 {"isItemDirectEnchant",true},{"isCountLimited",true},{"count",2}},
            Json{{"class","FullPowerPointStatusEffect"},{"value",20}}});
        return row;
    };
    auto timed = [](const string& kind, int turns, int value) {
        return Json{{"class",kind+"StatusEffect"},{"turn",turns},{"value",value},
                    {"isTurnLimited",true},{"isPassingTurnStart",true}};
    };
    auto scenario = [&](const string& name, const Json& row, auto verify) {
        ++scenarios;
        auto expect = [&](const string& field, int64_t actual, int64_t expected) {
            tests.push_back({{"case","transition "+name+" "+field},{"actual",actual},
                             {"expected",expected},{"ok",actual==expected}});
        };
        try {
            Position p(row);
            auto* c = p.core.get();
            auto& s = c->g.st;
            if (s.n_tes != 1) throw Error("Full power trigger missing");
            auto advance = [&] {
                if (session_step(c,2,0) || c->unsup || c->g.s_finished)
                    throw Error("Cannot advance to the next full power turn");
            };
            advance();
            expect("turn",s.turn,2);
            expect("attribute",s.current_parameter_type,2);
            expect("stance",s.idol_status_type,GK_STANCE_FULL_POWER);
            expect("new turn uses",s.tes[0].spent_in_turn,1);
            expect("new turn plays",s.turn_play_count,0);
            expect("new turn stamina spent",s.turn_consumed_stamina,0);
            verify(s,expect,advance);
        } catch (const std::exception& e) {
            tests.push_back({{"case","transition "+name+" execution"},{"actual",e.what()},
                             {"expected","successful transition"},{"ok",false}});
        }
    };

    for (int turns : {0,1,2}) {
        auto row = snapshot(blockItem);
        if (turns) row["statusList"].push_back(timed("BlockRestriction",turns,0));
        const string label = turns == 0 ? "control" : turns == 1 ? "expired" : "active";
        scenario("block "+label,row,[&](auto& s,auto expect,auto advance) {
            const int gain = turns == 2 ? 0 : 6;
            expect("restriction",s.block_restriction,turns == 2);
            expect("block",s.block,gain);
            expect("block gained",s.addition_block,gain);
            expect("points",s.full_power_point,16);
            expect("uses",s.tes[0].spent_total,1);
            advance();
            expect("next turn restriction",s.block_restriction,0);
            expect("next turn block",s.block,gain);
            expect("next turn gain",s.addition_block,0);
            expect("below threshold points",s.full_power_point,6);
            expect("below threshold uses",s.tes[0].spent_in_turn,0);
            expect("cumulative uses",s.tes[0].spent_total,1);
        });
    }

    // The event flag converts 30 block to 300 base points on each entry.
    // Timed modifiers are synthetic controls for the same scoring trigger.
    auto score = [&](const string& name, Json statuses, int expected) {
        auto row = snapshot(scoreItem);
        for (const auto& status : statuses) row["statusList"].push_back(status);
        scenario("score "+name,row,[&](auto& s,auto expect,auto advance) {
            expect("points",s.full_power_point,10);
            expect("total",s.score,expected);
            expect("vocal",s.score_vocal,0);
            expect("dance",s.score_dance,expected);
            expect("turn gain",s.current_turn_total_add_parameter,expected);
            expect("uses",s.tes[0].spent_total,1);
            advance();
            expect("next attribute",s.current_parameter_type,3);
            expect("previous dance",s.score_dance,expected);
            expect("visual",s.score_visual,1080);
            expect("next turn gain",s.current_turn_total_add_parameter,1080);
            expect("cumulative score",s.score,expected+1080);
            expect("next turn uses",s.tes[0].spent_in_turn,1);
            expect("cumulative uses",s.tes[0].spent_total,2);
        });
    };
    score("control",Json::array(),900);
    score("expired restriction",Json::array({timed("BlockRestriction",1,0)}),900);
    score("expired full power bonus",Json::array({timed("FullPowerLessonMultipleAdditive",1,100)}),900);
    score("live full power bonus",Json::array({timed("FullPowerLessonMultipleAdditive",2,100)}),930);
    score("expired lesson multiplier",Json::array({timed("LessonParameterMultiple",1,500)}),900);
    score("live lesson multiplier",Json::array({timed("LessonParameterMultiple",2,500)}),1350);

    // Give the event trigger a synthetic per-turn limit consumed on turn one.
    // Its old usage must not suppress the next trigger or erase its new usage.
    auto prior = snapshot(scoreItem);
    prior.update(Json{{"judgeParameter",120},{"judgeParameterVocal",120},
        {"currentTurnTotalAddParameter",120},{"currentTurnTotalBlock",30},
        {"totalConsumeStamina",4},{"currentTurnTotalConsumeStamina",4},
        {"turnCardPlayCount",1},{"examCardPlayCount",1}});
    prior["statusList"][0].update(Json{{"limitCountInTurn",1},{"limitCountInTurnRemain",0},{"count",1}});
    prior["itemList"][0]["fireCount"] = 1;
    scenario("spent turn cap",prior,[&](auto& s,auto expect,auto) {
        expect("vocal retained",s.score_vocal,120);
        expect("dance",s.score_dance,900);
        expect("cumulative score",s.score,1020);
        expect("turn gain",s.current_turn_total_add_parameter,900);
        expect("turn block",s.addition_block,0);
        expect("cumulative stamina spent",s.consumed_stamina,4);
        expect("cumulative uses",s.tes[0].spent_total,2);
    });
    return Json{{"assertions",tests.size()-before},{"scenarios",scenarios}};
}
}
