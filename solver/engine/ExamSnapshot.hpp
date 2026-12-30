#pragma once
#include <cstdint>
#include <limits>
#include <unordered_set>
#include <string>
#include <string_view>
#include <nlohmann/json.hpp>

namespace ExamMobile {
    // A missing/failed getter is different from a legitimate zero in a live exam.
    inline const char* SnapshotError(const nlohmann::json& row) {
        auto valid = [&](const char* key) {
            const auto v = row.find(key);
            if (v == row.end() || !v->is_number_integer()) return false;
            if (v->is_number_unsigned())
                return v->get<uint64_t>() <= uint64_t((std::numeric_limits<int64_t>::max)());
            return v->get<int64_t>() >= 0;
        };
        if (!valid("judgeParameter") || row.at("judgeParameter") > INT32_MAX)
            return "未能读取当前分数，等待重新采集";
        const auto played = row.find("isTurnCardPlayEnd");
        if (played == row.end() || !played->is_boolean() ||
            (row.contains("turnCardPlayCount") && !valid("turnCardPlayCount")) ||
            (row.contains("playableValueAddCount") && !valid("playableValueAddCount")))
            return "出牌次数未读全，等待重新采集";
        if (row.contains("hasLimit") && !row.at("hasLimit").is_boolean())
            return "分数上限未读全，等待重新采集";
        if (row.value("hasLimit",false) && row.contains("limitBorder") && !valid("limitBorder"))
            return "分数上限未读全，等待重新采集";
        if (!valid("stamina")) return "未能读取当前体力，等待重新采集";
        if (row.contains("maxStamina") && (!valid("maxStamina") ||
            row.at("maxStamina").get<int64_t>() < row.at("stamina").get<int64_t>()))
            return "体力上限不完整，等待重新采集";
        const auto effects = row.find("statusList");
        if (effects == row.end() || !effects->is_array()) return "未能读取当前状态，等待重新采集";
        bool panic = false;
        for (const auto& effect : *effects) {
            if (!effect.is_object() || !effect.contains("class") || !effect.at("class").is_string())
                return "未能读取当前状态，等待重新采集";
            const auto& type = effect.at("class").get_ref<const std::string&>();
            if (type.ends_with("PanicStatusEffect") || type == "Panic") panic = true;
        }
        const auto cards = row.find("cards");
        if (cards == row.end() || !cards->is_object()) return "牌面信息缺失，正在重新读取";
        struct Zone { const char* key; const char* message; };
        const Zone zones[] = {
            {"hand","正在重新读取手牌"}, {"deck","正在重新读取牌堆"},
            {"grave","正在重新读取弃牌"}, {"hold","正在重新读取保留牌"},
            {"lost","正在重新读取消耗牌"}, {"remove","正在重新读取移除牌"}
        };
        std::unordered_set<int> ids;
        for (const auto& zone : zones) {
            auto list = row.find(zone.key);
            if (list == row.end() || !list->is_array()) return zone.message;
            for (const auto& id : *list) {
                if (!id.is_number_integer() || id <= 0 || id > (std::numeric_limits<int>::max)())
                    return zone.message;
                const int instance = id.get<int>();
                if (!ids.insert(instance).second) return "牌区实例重复，正在重新读取";
                auto card = cards->find(std::to_string(instance));
                if (card == cards->end() || !card->is_object() ||
                    !card->contains("id") || !card->at("id").is_string() ||
                    card->at("id").get_ref<const std::string&>().empty() ||
                    (card->contains("solverErrors") && card->at("solverErrors").contains("card")))
                    return zone.message;
                const auto fixed = card->find("hasPanicStaminaFix");
                if ((fixed != card->end() && !fixed->is_boolean()) ||
                    (panic && std::string_view(zone.key)=="hand" && fixed==card->end()))
                    return "手牌费用未读全，等待重新采集";
            }
        }
        if (ids.empty()) return "等待牌区就绪";
        if (!row.contains("drinkList") || !row.at("drinkList").is_array()) return "正在重新读取饮料";
        if (auto e = row.find("solverErrors"); e != row.end()) {
            // Equipment failures are persistent for a malformed collection.
            // The solver marks those forecasts partial instead of retrying every frame.
            for (auto key : {"cards","currentTurnHandCardList",
                             "turnTargetStatusParameterTypeList","examCardPlayCount","playableValueAddCount",
                             "isTurnCardPlayEnd","turnCardPlayCount","hasLimit","limitBorder"})
                if (e->contains(key)) return "局面读取不完整，正在重新读取";
        }
        return nullptr;
    }
}
