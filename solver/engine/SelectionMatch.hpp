#pragma once
#include <nlohmann/json.hpp>

namespace ExamMobile {
// A displayed selector can outlive its queue entry. A later automatic
// effect is evidence only with the same source and a resolved effect chain.
// The caller must still check the entire candidate set and selection bounds.
inline bool SelectionEffectMatches(const nlohmann::json& live,const nlohmann::json& group){
    using Json=nlohmann::json;
    auto read=[](const Json& row,const char* key)->const Json&{
        static const Json empty;
        const auto it=row.find(key);
        return it==row.end()?empty:*it;
    };
    const auto& queued=read(live,"selectorEffectId");
    if(queued.is_null()||queued==""||queued==read(group,"effect"))return true;
    if(read(live,"selectorCommandSource")=="playLog")return false;
    const auto& following=read(group,"followingEffects");
    if(!queued.is_string()||!following.is_array()||
       std::find(following.begin(),following.end(),queued)==following.end())return false;
    const auto& item=read(live,"selectorItemId");
    const auto& drink=read(live,"selectorDrinkId");
    const auto& uid=read(live,"selectorEnchantUid");
    const bool hasItem=item.is_string()&&!item.get_ref<const std::string&>().empty();
    const bool hasDrink=drink.is_string()&&!drink.get_ref<const std::string&>().empty();
    if(hasItem||read(group,"followingItem").is_string())
        return hasItem&&!hasDrink&&item==read(group,"followingItem")&&
               (!read(group,"followingUid").is_number_integer()||uid==read(group,"followingUid"));
    if(hasDrink)return drink==read(group,"followingDrink");
    const auto& card=read(live,"selectorPlayed");
    return card.is_number_integer()&&card>0&&card==read(group,"followingCard");
}

}
