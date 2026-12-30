#pragma once
#define EXAM_STATE_EVIDENCE 1

namespace ExamMobile {
namespace StateEvidence {
using IdMap=std::map<int,int>;
using Choices=std::vector<std::vector<int>>;

// Only freshly generated instances can be assigned observed numbers. A card
// present before the action must retain its own ID, even among identical copies.
inline IdMap bindGenerated(const Position& source,const Core& predicted,const Core& observed){
    IdMap result;
    std::unordered_set<int> used;
    for(size_t z=0;z<std::size(predicted.g.zone_n);++z){
        if(predicted.g.zone_n[z]!=observed.g.zone_n[z])continue;
        for(int i=0;i<predicted.g.zone_n[z];++i){
            const auto& a=predicted.g.cards[predicted.g.zone[z][i]];
            const auto& b=observed.g.cards[observed.g.zone[z][i]];
            if(!a.number.g||b.number.g||a.produce_card_id!=b.produce_card_id||
               source.slots.count(b.number.n)||field(source.row,"cards").contains(to_string(b.number.n))||
               !used.insert(b.number.n).second)continue;
            result.emplace(a.number.n,b.number.n);
        }
    }
    return result;
}
inline int number(const CardNo& c,const IdMap& ids){
    if(!c.g)return c.n;
    auto it=ids.find(c.n);
    return it==ids.end()?-c.n:it->second;
}
inline Choices answers(const BindLog& log,const IdMap& ids){
    Choices groups;
    for(int i=0;i<log.n_selects;++i){
        const auto& s=log.selects[i];
        auto& group=groups.emplace_back();
        for(int j=0;j<s.n_picked;++j)group.push_back(number(s.picked[j],ids));
        std::sort(group.begin(),group.end());
    }
    return groups;
}
inline Json labels(const Data& db,const int32_t* ids,int n){
    std::vector<string> out;
    for(int i=0;i<n;++i)out.push_back(db.label(ids[i]));
    std::sort(out.begin(),out.end());
    return out;
}
inline Json signature(const Data& db,const Core& c,const IdMap& ids={},
                      const std::vector<int>* bottleSlots=nullptr,bool equipment=false){
    const auto& g=c.g;
    const auto& s=g.st;
    Json out{{"turn",s.turn},{"played",s.play_count},{"turnPlays",s.turn_play_count},{"playable",s.playable},
        {"score",s.score},{"hp",s.stamina},{"block",s.block},{"rng",g.rng},{"focus",s.lesson_buff},
        {"vocal",s.score_vocal},{"dance",s.score_dance},{"visual",s.score_visual},
        {"review",s.review},{"stance",s.idol_status_type},{"stage",s.idol_status_step_count},
        {"fullPower",s.full_power_point},{"finished",bool(g.s_finished)},
        {"usedSupports",labels(db,g.d_turn_used_support_ids,g.d_n_turn_used_support_ids)}};
    auto& drinks=out["drinks"]=Json::array();
    for(int i=0;i<g.n_drinks;++i)
        drinks.push_back({bottleSlots?bottleSlots->at(i):i+1,db.label(g.drinks[i])});
    auto& tasks=out["missions"]=Json::array();
    for(int i=0;i<s.n_missions;++i)tasks.push_back({db.label(s.mission_trigger[i]),s.mission_hits[i]});
    static constexpr const char* zones[]={"deck","hand","grave","hold","lost","remove","fused"};
    static_assert(std::size(zones)==std::size(GkmsState{}.zone_n));
    for(size_t z=0;z<std::size(zones);++z){
        auto& order=out[zones[z]]=Json::array();
        for(int j=0;j<g.zone_n[z];++j){
            const int slot=g.zone[z][j];
            const auto& x=g.cards[slot];
            const int instance=number(x.number,ids);
            order.push_back(instance);
            // The layer list is a multiset. A unique ID list alone loses the
            // second application of an identical effect on the very same copy.
            std::map<string,int> layers;
            for(int k=0;k<x.n_grows;++k)++layers[db.label(x.grows[k])];
            const auto prefix="card."+to_string(instance)+".";
            out[prefix+"identity"]={db.label(x.produce_card_id),x.current_upgrade_count,
                                    x.base_upgrade_count,x.temporary_upgrade_count};
            out[prefix+"growth"]=layers;
            out[prefix+"supports"]=labels(db,x.support_upgrade_ids,x.n_support_upgrade_ids);
            out[prefix+"enchant"]={x.has_card_status_enchant?db.label(x.card_status_enchant):string(),
                x.enchant_fired,x.has_stance_count_base?x.stance_count_base:-1};
        }
    }
    // A fresh dump has only the remaining use count for most effects. The
    // native engine may keep spent rows until the next compaction.
    std::vector<Json> triggers;
    for(int i=0;i<s.n_tes;++i){
        const auto& t=s.tes[i];
        if(!t.remaining_turns||(t.limit_count>=0&&t.spent_total>=t.limit_count))continue;
        const auto total=t.limit_count<0?-1:t.limit_count-t.spent_total;
        const auto turn=t.limit_count_in_turn<0?-1:t.limit_count_in_turn-t.spent_in_turn;
        const auto* tr=trig_row(&c,t.trigger);
        const bool phased=tr&&(trig_has_phase(&c,tr,23)||trig_has_phase(&c,tr,25)||trig_has_phase(&c,tr,59));
        triggers.push_back({db.label(t.enchant_id),db.label(t.trigger),total,turn,phased?t.phase_count:0,
                            t.interval44_count,t.interval52_count,t.interval53_count});
    }
    std::sort(triggers.begin(),triggers.end());
    out["triggers"]=std::move(triggers);
    if(equipment){
        // Historical logs with no item list have no evidence of lifetime
        // usage. Keep that distinct from an observed counter equal to zero.
        const auto& m=s.trigger_effect_spent_totals;
        auto& used=out["equipmentUses"]=Json::object();
        for(int i=0;i<m.n;++i){
            const auto limit=map_get(&s.trigger_effect_limits,m.key[i],-1);
            if(limit>=0)used[db.label(m.key[i])]={{"remaining",limit-m.val[i]}};
            else used[db.label(m.key[i])]={{"spent",m.val[i]}};
        }
    }
    return out;
}
inline Json differences(const Json& predicted,const Json& observed){
    Json result=Json::object();
    for(const auto& [key,value]:observed.items()){
        const auto& actual=field(predicted,key.c_str());
        if(actual!=value)result[key]={{"simulated",actual},{"observed",value}};
    }
    for(const auto& [key,value]:predicted.items())if(!observed.contains(key))
        result[key]={{"simulated",value},{"observed",nullptr}};
    return result;
}
// Annotate only excess simulation layers. These annotations cannot turn a
// failed comparison into a match. Relevance concerns the current resolved
// card only, not later upgrades, card replacement, or a whole-route result.
inline void explainGrowth(const Position& live,Json& diff){
    for(const auto& [id,slot]:live.slots){
        auto it=diff.find("card."+to_string(id)+".growth");
        if(it==diff.end())continue;
        const auto& predicted=it->at("simulated");
        const auto& actual=it->at("observed");
        if(!predicted.is_object()||!actual.is_object())continue;
        auto* c=live.core.get();
        const auto* resolved=refresh_card(c,slot);
        if(!resolved||c->unsup)continue;
        const auto* def=rrow(c,resolved);
        bool scores=false,repeats=false;
        for(int k=0;k<resolved->n_play;++k){
            const auto* effect=eff_ptr(c,resolved->play[k].effect);
            if(!effect){scores=repeats=true;break;}
            switch(effect->type){
                case 1:case 23:case 56:case 118:case 132:case 183:scores=repeats=true;break;
                case 147:scores=true;break;
            }
        }
        (*it)["cardId"]=live.db.label(c->g.cards[slot].produce_card_id);
        for(const auto& [key,count]:predicted.items()){
            if(count.get<int64_t>()<=num(actual,key.c_str()))continue;
            const auto idx=BY(c,6,live.db.id(key));
            if(idx<0)continue;
            auto type=c->M->grows[idx].type;
            const char* why=nullptr;
            if((type==1||type==2)&&!scores)why="no direct score effect";
            if((type==3||type==4)&&!repeats)why="no repeatable score effect";
            if(type==13&&def->cost_type==5)why="full-power cost";
            else if(type==13&&def->has_force&&def->force>0)why="piercing stamina cost";
            else if(type==13&&!def->stamina&&!def->force)why="no base stamina cost";
            if(why)(*it)["currentCard"][key]=why;
        }
    }
}
// Recorded selections bypass the combination budget. Resolve each instance
// against the actual pool of that prompt, after any earlier choice effects.
struct ConfirmedLog : BindLog {
    const Choices* groups=nullptr;
    bool invalid=false;
    static int select(void* context,int32_t,int64_t lo,int64_t hi,const int32_t* slots,int32_t count,int64_t* picked){
        if(!lo&&!hi)return -1;
        auto& c=*static_cast<Core*>(context);
        auto& log=*static_cast<ConfirmedLog*>(c.blog);
        if(size_t(log.n_selects)>=log.groups->size()){log.invalid=true;return 0;}
        const auto& ids=log.groups->at(log.n_selects);
        if(ids.size()>GKMS_MAX_SMALL||int64_t(ids.size())<std::min<int64_t>(lo,count)||
           int64_t(ids.size())>(hi?hi:lo)){log.invalid=true;return 0;}
        int matched=0;
        for(int j=0;j<count;++j){
            const auto& id=c.g.cards[slots[j]].number;
            if(id.g||std::find(ids.begin(),ids.end(),id.n)==ids.end())continue;
            if(size_t(matched)>=ids.size()){log.invalid=true;return 0;}
            picked[matched++]=j;
        }
        if(size_t(matched)!=ids.size())log.invalid=true;
        return matched;
    }
};
inline Json compare(const Position& from,const Position& to,int kind,int index,
                    const Choices& confirmed={},int limit=4096){
    if(from.release!=to.release)throw Error("different solver packs");
    const bool equipment=!from.itemGap&&!to.itemGap&&field(from.row,"itemList").is_array()&&
                         field(to.row,"itemList").is_array();
    const auto observed=signature(to.db,*to.core,{},&to.bottles,equipment);
    auto bottles=from.bottles;
    if(kind==1){
        if(index<0||size_t(index)>=bottles.size())throw Error("unknown drink slot");
        bottles.erase(bottles.begin()+index);
        if(field(from.row,"drinkList").size()==field(to.row,"drinkList").size()+1)
            for(size_t j=size_t(index);j<bottles.size();++j)--bottles[j];
    }
    int tried=0,compatible=0,matches=0;
    Json closest,options=Json::array();
    auto check=[&](const Core& child,const BindLog& log){
        ++tried;
        const auto binding=bindGenerated(from,child,*to.core);
        auto chosen=answers(log,binding);
        if(!confirmed.empty()&&chosen!=confirmed)return;
        ++compatible;
        auto diff=differences(signature(from.db,child,binding,&bottles,equipment),observed);
        if(diff.empty()){
            if(++matches<=8)options.push_back(chosen);
        }else if(closest.is_null()||diff.size()<closest.size())closest=std::move(diff);
    };
    auto c=std::make_unique<Core>(*from.core);
    auto trace=std::make_unique<ConfirmedLog>();
    c->blog=trace.get();
    if(!confirmed.empty()){trace->groups=&confirmed;c->select_cb=ConfirmedLog::select;}
    bool complete=true;
    const int rc=session_step(c.get(),kind,index);
    if(!confirmed.empty()){
        if(trace->invalid||size_t(trace->n_selects)!=confirmed.size())throw Error("recorded choice outside legal pool");
        if(rc||trace->overflow||c->unsup)throw Error("recorded action did not complete");
        check(*c,*trace);
    }else if(trace->n_selects){
        complete=visitSelections(*from.core,kind,index,limit,[]{return true;},check);
    }else{
        if(rc||trace->overflow||c->unsup)throw Error("unsupported step");
        check(*c,*trace);
    }
    Json result{{"tried",tried},{"compatible",compatible},{"matches",matches},{"complete",complete},
        {"matchedChoices",std::move(options)},{"confirmed",!confirmed.empty()}};
    result["equipmentUsesChecked"]=equipment;
    if(equipment)for(const auto& [id,before]:from.observedFires){
        auto after=to.observedFires.find(id);
        if(after!=to.observedFires.end()&&after->second!=before)
            result["rawFireCounts"][from.db.label(id)]={before,after->second};
    }
    if(!matches&&!closest.is_null()){
        explainGrowth(to,closest);
        result["differences"]=std::move(closest);
    }
    return result;
}
} // namespace StateEvidence

inline Json CheckStateEvidence(const Json& data,Json& tests){
    const auto start=tests.size();
    int scenarios=0;
    auto expect=[&](const string& name,const Json& actual,const Json& expected){
        tests.push_back({{"case","State evidence "+name},{"actual",actual},{"expected",expected},{"ok",actual==expected}});
    };
    // Public customization 043 grants two growth effects on up to two
    // alpha cards. The second activation may choose a different subset.
    auto snapshot=[&](bool twice,bool after){
        auto row=data.at("tops").at(1);
        row.update(Json{{"turn",after?12:11},{"block",after?36:40},{"currentParameterType",1},
            {"turnTargetStatusParameterTypeList",std::vector<int>(12,1)},{"vocalBonusPermil",1000},
            {"cards",Json::object()},{"statusList",Json::array()},{"currentTurnHandCardList",Json::array()},
            {"examCardPlayCount",int(after)},{"currentTurnTotalConsumeStamina",0}});
        row["cards"]["4"]={{"id","p_card-01-ref-2_121"},{"up",1},
            {"customizeOtherSideIdList",{"p_card_custom-refine_plan1-043"}},{"customizeOtherSideCountList",{1}}};
        for(int n:{5,6,7,8})row["cards"][to_string(n)]={{"id","p_card-00-act-0_001"},{"up",0}};
        for(int n=23;n<=(after?(twice?27:26):25);++n)
            row["cards"][to_string(n)]={{"id","p_card-01-ref-1_099"},{"up",0},{"isEndTurnLost",true}};
        for(auto key:{"24","25"}){
            auto& card=row["cards"][key];
            const int layers=twice?(after?2:0):(after?3:2);
            if(layers)card["growEffectIdList"]={"g_effect-lesson_buff_add-6","g_effect-lesson_count_add-2"};
            auto& effects=card["affectGrowEffectIdList"]=Json::array();
            for(int i=0;i<layers;++i)for(const auto& effect:card.at("growEffectIdList"))effects.push_back(effect);
        }
        row["hand"]=after?Json::array({5,6,twice?23:7}):Json::array({4});
        row["deck"]=after?Json::array({8,25,24}):Json::array({5,6,twice?23:7,8,25,24});
        row["hold"]=Json::array({twice?7:23});
        row["drinkList"]=Json::array({Json{{"id","pdrink_00-1-001"}},Json{{"id","pdrink_00-1-004"}}});
        if(after){
            row["grave"]=twice?Json::array({26,27}):Json::array({26});
            row["lost"]={4};
            row["judgeParameter"]=row["judgeParameterVocal"]=twice?30:2;
            row["statusList"].push_back({{"class","LessonBuffStatusEffect"},{"value",twice?26:13}});
        }else if(twice)row["statusList"].push_back({{"class","PlayCountBuffStatusEffect"},
            {"playCount",1},{"count",1},{"searchId","p_card_search-n-r-sr-ssr-playing"}});
        for(const auto& n:row.at("hand")){
            const auto& card=row.at("cards").at(n.dump());
            row["currentTurnHandCardList"].push_back({{"id",card.at("id")},{"upgradeCount",card.at("up")}});
        }
        return row;
    };
    for(bool twice:{true,false}){
        auto row=snapshot(twice,false),after=snapshot(twice,true);
        Position from(row),to(after);
        auto result=StateEvidence::compare(from,to,0,0);
        const string name=twice?"double ":"single ";
        ++scenarios;
        expect(name+"complete",result.at("complete"),true);
        expect(name+"variants",result.at("tried"),twice?49:4);
        expect(name+"matching assignments",result.at("matches"),1);
        const StateEvidence::Choices pair(twice?2:1,std::vector<int>{24,25});
        expect(name+"targets",result.at("matchedChoices"),Json::array({pair}));
        if(!twice)continue;
        auto wrong=pair;wrong[1]={23,24};
        expect("wrong confirmation rejected",StateEvidence::compare(from,to,0,0,wrong).at("matches"),0);
        expect("confirmed choices without search",StateEvidence::compare(from,to,0,0,pair,0).at("matches"),1);
        auto reference=StateEvidence::signature(to.db,*to.core);
        auto control=[&](const string& name,auto change){
            ++scenarios;
            auto c=std::make_unique<Core>(*to.core);
            change(*c);
            const auto diff=StateEvidence::differences(StateEvidence::signature(to.db,*c),reference);
            expect(name+" detected",diff.contains(name),true);
        };
        control("card.25.growth",[&](Core& c){--c.g.cards[to.slots.at(25)].n_grows;});
        control("card.24.growth",[&](Core& c){c.g.cards[to.slots.at(24)].grows[0]=to.db.id("g_effect-lesson_buff_add-3");});
        control("card.24.enchant",[&](Core& c){++c.g.cards[to.slots.at(24)].enchant_fired;});
        const auto support=std::find_if(to.db.strings.begin(),to.db.strings.end(),
            [](const string& id){return id.rfind("s_card-",0)==0;});
        if(support==to.db.strings.end())throw Error("missing support table");
        control("card.25.supports",[&](Core& c){
            auto& card=c.g.cards[to.slots.at(25)];
            card.support_upgrade_ids[card.n_support_upgrade_ids++]=to.db.id(*support);
        });
        control("usedSupports",[&](Core& c){c.g.d_turn_used_support_ids[c.g.d_n_turn_used_support_ids++]=to.db.id(*support);});
        control("hold",[](Core& c){std::swap(c.g.zone[Z_HOLD][0],c.g.zone[Z_HAND][0]);});
        control("deck",[](Core& c){std::swap(c.g.zone[Z_DECK][1],c.g.zone[Z_DECK][2]);});
        control("drinks",[](Core& c){std::swap(c.g.drinks[0],c.g.drinks[1]);});
        auto shifted=after;
        shifted["drinkList"].insert(shifted["drinkList"].begin(),nullptr);
        Position wrongSlots(shifted);
        ++scenarios;
        expect("physical drink slots",StateEvidence::compare(from,wrongSlots,0,0).at("matches"),0);
        auto withTrigger=after;
        withTrigger["statusList"].push_back({{"class","TriggerEffectStatusEffect"},
            {"statusEnchantId","enchant-p_item_effect_01-1-071-refine-enc01"},
            {"isCountLimited",true},{"count",2},{"limitCountInTurn",1},{"limitCountInTurnRemain",1}});
        Position trigger(withTrigger);
        if(trigger.core->g.st.n_tes!=1)throw Error("missing trigger evidence");
        auto unspent=StateEvidence::signature(trigger.db,*trigger.core);
        auto& t=trigger.core->g.st.tes[0];
        ++scenarios;
        ++t.spent_total;
        expect("trigger uses",StateEvidence::differences(StateEvidence::signature(trigger.db,*trigger.core),
                                                         unspent).contains("triggers"),true);
        --t.spent_total;++t.spent_in_turn;
        expect("trigger uses this turn",StateEvidence::differences(StateEvidence::signature(trigger.db,*trigger.core),
                                                                   unspent).contains("triggers"),true);
    }
    return {{"assertions",tests.size()-start},{"scenarios",scenarios}};
}
} // namespace ExamMobile
