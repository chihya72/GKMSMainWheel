// Included in Position. Restore table identities and counters from the same
// snapshot. Neither card labels nor base permils determine live probabilities.
bool supportGap=false,itemGap=false,supportRecovered=false,openingBound=false;
// ProduceItemData.FireCount can include forecasts. Keep the observation for
// diagnostics, independently of the remaining charges on the live enchant.
std::map<int,int64_t> observedFires;
bool turnIdentityGap=false,phaseGap=false,fusionGap=false,randomGap=false;
string confidenceIssue() const {
    if(competition.partial)return competitionNote();
    const auto equipment=equipmentNote();
    if(!equipment.empty())return equipment;
    if(randomGap)return "随机状态未读全";
    if(turnIdentityGap)return "回合初手牌待核验";
    if(phaseGap)return "强化次数待核验";
    if(fusionGap)return "融合状态待核验";
    return uncertainInput;
}
string equipmentNote()const{
    if(supportGap&&itemGap)return "支援卡和道具未读全";
    if(supportGap)return "支援卡未读全";
    if(itemGap)return "P 道具未读全";
    return {};
}

// ExamExtensions.IsValid(ProduceParameterType, ProduceStepType) in 3.7.3.
// A lesson uses its step even when a card changes the current attribute.
// Auditions use the attribute of each future turn instead.
static bool lessonSupport(int attribute,int64_t step){
    if(!attribute)return true;
    switch(step){
        case 1:case 2:case 3:case 19:case 20:case 29:case 30:
        case 35:case 36:case 37:case 38:return attribute==1;
        case 4:case 5:case 6:case 21:case 22:case 31:case 32:
        case 39:case 40:case 41:case 42:return attribute==2;
        case 7:case 8:case 9:case 23:case 24:case 33:case 34:
        case 43:case 44:case 45:case 46:return attribute==3;
        default:return false;
    }
}
void restoreEquipment(){
    auto& g=core->g;
    const auto& reads=field(row,"collectionReads");
    const auto& errors=field(row,"solverErrors");
    const auto& observed=field(row,"supportCardList");
    const auto& setup=field(row,"setupInputs");
    const auto& baseline=field(setup,"supports");
    const auto& itemIds=field(setup,"itemIds");
    const bool checkSetup=row.contains("setupInputs");
    const auto& used=field(row,"turnUseSupportCardIdList");
    const auto& items=field(row,"itemList");
    const auto mismatch=[&](const char* key,const char* peak,const Json& list){
        if(!reads.is_object())return false;
        return !list.is_array()||num(field(reads,key),"count",-1)!=int64_t(list.size())||
            num(reads,peak)>int64_t(list.size());
    };
    const auto validSupport=[&](const Json& v){
        const auto pm=num(v,"produceCardUpgradePermil",-1),attr=num(v,"filterParameterType",-1);
        return sid(v,"supportCardId")>=0&&str(v,"cardSearchId")=="p_card_search-hand"&&
               pm>=0&&pm<=INT32_MAX&&attr>=0&&attr<=3;
    };
    const bool verified=baseline.is_array()&&baseline.size()<=std::size(rd.supports)&&
        std::all_of(baseline.begin(),baseline.end(),validSupport);
    // Keep the client's ordered setup array, never a guessed master permil.
    // P-item counters are mutable and must only come from the live model.
    supportRecovered=verified&&baseline.size()>observed.size()&&
        (!observed.is_array()||std::all_of(observed.begin(),observed.end(),[&](const Json& v){return std::find(baseline.begin(),baseline.end(),v)!=baseline.end();}));
    const auto& supports=supportRecovered?baseline:observed;
    supportGap=(checkSetup&&(!verified||baseline!=observed))||
        mismatch("supports","supportSlotsSeen",observed)||errors.contains("supportCardList")||
        errors.contains("turnUseSupportCardIdList")||(row.contains("supportCardList")&&!supports.is_array())||
        (!supports.empty()&&!used.is_array());
    itemGap=mismatch("items","itemSlotsSeen",items)||errors.contains("itemList")||
        (row.contains("itemList")&&!items.is_array());
    if(checkSetup){
        if(!itemIds.is_array()||itemIds.size()!=items.size())itemGap=true;
        else for(size_t i=0;i<itemIds.size();++i)
            if(!items.is_array()||!itemIds[i].is_string()||itemIds[i]!=field(items[i],"id"))itemGap=true;
    }
    const bool course=tops.mode.course()||str(row,"mode")=="Seminar";
    const auto step=num(row,"stepType",-1);
    std::unordered_set<string> equipped;
    // The inner loop must preserve client order, including zero-probability
    // rolls. Only the per-turn used set suppresses a duplicate activation.
    for(const auto& v:supports){
        const auto id=sid(v,"supportCardId");
        const auto filter=num(v,"filterParameterType",-1),pm=num(v,"produceCardUpgradePermil",-1);
        const auto* sr=search_row(core.get(),sid(v,"cardSearchId"));
        if(id<0||!sr||sr->pos!=2||str(v,"cardSearchId")!="p_card_search-hand"||
           filter<0||filter>3||pm<0||pm>INT32_MAX||rd.n_supports>=int(std::size(rd.supports))){
            supportGap=true;continue;
        }
        equipped.insert(str(v,"supportCardId"));
        if(course&&step>=0&&!lessonSupport(int(filter),step))continue;
        if(course&&step<0&&filter)supportGap=true;
        append(rd.supports,rd.n_supports)={id,pm,course&&step>=0?0:int(filter),sr->pos};
    }
    auto checkId=[&](const Json& v){
        if(!v.is_string()||!equipped.count(v.get_ref<const string&>()))supportGap=true;
    };
    for(const auto& v:used){
        checkId(v);
        const int id=lookup(v);
        if(id<0||support_used(core.get(),id))continue;
        if(g.d_n_turn_used_support_ids>=int(std::size(g.d_turn_used_support_ids))){supportGap=true;continue;}
        append(g.d_turn_used_support_ids,g.d_n_turn_used_support_ids)=id;
    }
    for(const auto& card:field(row,"cards")){
        if(field(card,"solverErrors").contains("supportUpgradeIdList"))supportGap=true;
        for(const auto& v:field(card,"supportUpgradeIdList"))checkId(v);
    }
    for(const auto& v:items){
        if(str(v,"id").empty()||num(v,"fireCount",-1)<0||!field(v,"fireLimit").is_number_integer()||
           (reads.is_object()&&(!field(v,"reactionCount").is_number_integer()||
             !field(v,"fireInterval").is_number_integer())))itemGap=true;
    }
}

void itemCounts(ExamStateP& st,TES& t,const Json& x){
    const auto id=str(x,"triggerItemId");
    const auto& issues=field(x,"solverErrors");
    const bool direct=flag(x,"isItemDirectEnchant",!id.empty());
    if(issues.contains("triggerItemId")||(direct&&id.empty())||
       (!id.empty()&&issues.contains("isItemDirectEnchant")))itemGap=true;
    if(!direct)return;
    // The item may own several effects. A missing per-effect remainder
    // must never become an unlimited trigger or silently give back a use.
    if((flag(x,"isCountLimited")&&num(x,"count",-1)<0)||issues.contains("isCountLimited")){
        itemGap=true;
        t.limit_count=0;
    }
    if(issues.contains("isCountInTurnLimited")||issues.contains("limitCountInTurn")||
       (flag(x,"isCountInTurnLimited")&&num(x,"limitCountInTurn",-1)<0)){
        itemGap=true;
        t.limit_count_in_turn=0;
    }
    if(t.limit_count_in_turn>0){
        const auto remain=num(x,"limitCountInTurnRemain",-1);
        if(remain<0||remain>t.limit_count_in_turn){
            itemGap=true;
            t.spent_in_turn=t.limit_count_in_turn;
        }
    }
    if(t.enchant_id<0||id.empty())return;
    const Json* item=nullptr;
    const auto& owner=field(x,"triggerItem");
    bool duplicate=false;
    for(const auto& v:field(row,"itemList"))if(str(v,"id")==id){
        if(item){duplicate=true;break;}
        item=&v;
    }
    if(!item&&(row.contains("itemList")||row.contains("collectionReads")))itemGap=true;
    if(owner.is_object()&&num(owner,"fireCount",-1)>=0&&field(owner,"fireLimit").is_number_integer())
        item=&owner;
    else if(duplicate){item=nullptr;itemGap=true;}
    if(item){
        const auto cap=num(*item,"fireLimit");
        const auto used=num(*item,"fireCount",-1);
        if(used<0||used>INT32_MAX||cap>INT32_MAX)itemGap=true;
        else{
            // TriggerEffectStatusEffect.Count is remaining, including zero.
            // ReactionCount is not the number of uses. Never deduct FireCount
            // a second time or replenish a spent enchant after restoration.
            observedFires[t.enchant_id]=used;
            // Preserve the observed counter as an offset only. Cross-snapshot
            // comparisons use limit - spent, not the potentially shared offset.
            t.spent_total=used;
            if(t.limit_count>=0)t.limit_count+=t.spent_total;
            else if(cap>0&&!x.contains("isCountLimited"))t.limit_count=cap;
        }
    }
    map_set(&st.trigger_effect_limits,t.enchant_id,t.limit_count,core.get());
    map_set(&st.trigger_effect_spent_totals,t.enchant_id,t.spent_total,core.get());
    if(core->unsup)throw Error("道具效果超出引擎容量");
}
