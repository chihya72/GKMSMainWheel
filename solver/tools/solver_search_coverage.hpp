#pragma once
#include <algorithm>
#include <map>
#include <vector>

namespace ExamMobile {
namespace SearchCoverage {
struct Candidate {
    const Json* raw;
    const CardRow* compiled;
    int sid,level;
};

// Reference predicates use the untranslated source fields. A card with the
// right ID but a different upgrade is a separate candidate.
inline bool accepts(const Json& search,const Json& card,bool anyGroup) {
    auto allowed=[&](const char* filter,const char* attr){
        const auto& values=search.at(filter);
        return values.empty()||std::find(values.begin(),values.end(),card.at(attr))!=values.end();
    };
    if(!allowed("produceCardIds","id")||!allowed("upgradeCounts","upgradeCount")||
       !allowed("cardCategories","category")||!allowed("cardRarities","rarity"))return false;
    if(search.at("planType")!="ProducePlanType_Unknown"&&search.at("planType")!=card.at("planType"))return false;
    if(!str(search,"cardSearchTag").empty()&&search.at("cardSearchTag")!=card.at("searchTag"))return false;
    if(search.at("staminaMinMaxType")=="ConditionMinMaxType_MinMax"){
        const auto cost=num(card,"forceStamina")?num(card,"forceStamina"):num(card,"stamina");
        if(cost<num(search,"staminaMin")||cost>num(search,"staminaMax"))return false;
    }
    const auto& required=search.at("effectGroupIds");
    const auto& actual=card.at("effectGroupIds");
    auto present=[&](const Json& id){return std::find(actual.begin(),actual.end(),id)!=actual.end();};
    return anyGroup&&!required.empty()?std::any_of(required.begin(),required.end(),present):
        std::all_of(required.begin(),required.end(),present);
}

struct Trial {
    const Json& raw;
    const string id;
    Json& tests;
    int& scenarios;
    bool positive=false,negative=false,boundary=false,failed=false;
    string detail;
    bool expect(const string& label,const Json& actual,const Json& expected){
        const bool ok=actual==expected;
        tests.push_back({{"case","Search "+id+" "+label},{"ok",ok},{"actual",actual},
                         {"expected",expected},{"id",id},{"table","searches"}});
        if(!ok&&!failed)detail=label;
        failed|=!ok;
        return ok;
    }

    // Pool searches generate new instances. They never enumerate a zone.
    // Asking for one more than the eligible weight exposes every member and
    // its multiplicity without relying on any particular random permutation.
    void pool(const Position& p,int sid,const SearchRow& sr,const Json& pools,
              const std::map<std::pair<string,int>,string>& plans){
        const auto poolId=str(raw,"produceCardPoolId");
        const auto found=std::find_if(pools.begin(),pools.end(),[&](const Json& x){return str(x,"id")==poolId;});
        if(found==pools.end()){detail="source pool missing";return;}
        const auto& ratios=found->at("produceCardRatios");
        expect("pool reference",p.db.label(sr.pool),poolId);
        auto* base=p.core.get();
        const int pi=BY(base,4,sr.pool);
        if(!expect("compiled pool",pi>=0,true))return;
        const auto& compiled=base->M->pools[pi];
        Json expected=Json::array(),actual=Json::array();
        for(const auto& entry:ratios)
            expected.push_back(Json::array({entry.at("id"),entry.at("upgradeCount"),entry.at("ratio")}));
        for(int i=0;i<compiled.n_ent;++i){
            auto e=P64(base,compiled.ent_off+3*i);
            actual.push_back(Json::array({p.db.label(int(e[0])),e[2],e[1]}));
        }
        if(!expect("ordered pool ID, upgrade and ratio",actual,expected))return;
        int included=0,excluded=0;
        bool bounds=true;
        for(int plan=1;plan<=3;++plan){
            const auto name="ProducePlanType_Plan"+to_string(plan);
            std::vector<string> eligible;
            for(const auto& v:ratios){
                const auto key=std::make_pair(str(v,"id"),int(num(v,"upgradeCount")));
                const auto& category=plans.at(key);
                if(category!=name&&category!="ProducePlanType_Common"){++excluded;continue;}
                eligible.insert(eligible.end(),v.at("ratio").get<int>(),key.first+"/"+to_string(key.second));
            }
            std::sort(eligible.begin(),eligible.end());
            auto generate=[&](int count){
                ++scenarios;
                auto copy=std::make_unique<Core>(*base);
                auto* c=copy.get();
                auto round=*c->R;
                round.n_research_cards=0;
                c->R=&round;
                c->g.st.plan_type=plan+1;
                // No card can be upgraded by an on-draw support in this fixture.
                c->g.d_hand_limit=zlen(c,Z_HAND);
                Eff effect{};
                effect.search=sid;effect.move_pos=1;
                effect.pick_min=effect.pick_max=count;
                effect.has_pick_min=effect.has_pick_max=1;
                int16_t made[GKMS_MAX_CARDS]{};
                int n=0;
                apply_card_create_search(c,&effect,made,&n);
                if(c->unsup)throw Error("pool generation unsupported "+to_string(c->unsup_info));
                std::vector<string> result;
                for(int i=0;i<n;++i){
                    const auto& cd=c->g.cards[made[i]];
                    result.push_back(p.db.label(cd.produce_card_id)+"/"+to_string(cd.current_upgrade_count));
                }
                std::sort(result.begin(),result.end());
                return result;
            };
            const auto one=generate(1);
            const auto all=generate(int(eligible.size())+1);
            bool valid=eligible.empty()?one.empty():
                one.size()==1&&std::binary_search(eligible.begin(),eligible.end(),one.front());
            expect(name+" one eligible draw",valid,true);
            bounds&=expect(name+" excess request and plan exclusions",all,eligible);
            if(valid&&!one.empty())++included;
        }
        positive=included>0;
        negative=excluded>0&&bounds;
        boundary=bounds;
        if(!failed)detail="ProduceCardPool "+poolId+", three plans, one draw and weighted exhaustion";
    }

    void stamina(const Position& p,const SearchRow& sr,const Candidate& good){
        // Current cards do not reach the upper threshold. Only this copy of
        // one card definition is varied. The real search stays untouched.
        auto copy=std::make_unique<Core>(*p.core);
        auto master=*copy->M;
        auto row=*good.compiled;
        master.cards=&row;master.n_cards=1;copy->M=&master;
        Resolved r{};
        const auto lo=num(raw,"staminaMin"),hi=num(raw,"staminaMax");
        for(bool penetrating:{false,true}){
            for(auto cost:{lo-1,lo,lo+1,hi-1,hi,hi+1}){
                ++scenarios;
                row.has_force=penetrating;row.force=penetrating?cost:0;
                row.has_stamina=!penetrating;row.stamina=penetrating?0:cost;
                const int hit=search_match(copy.get(),&sr,&r,good.sid,good.level,0);
                boundary&=expect(string(penetrating?"forceStamina ":"stamina ")+to_string(cost),
                                 bool(hit),lo<=cost&&cost<=hi);
            }
        }
    }

    void zones(const Position& p,int sid,const SearchRow& sr,int pos,const Candidate& good,
               const Candidate* bad,int limit,bool random){
        auto copy=std::make_unique<Core>(*p.core);
        auto* c=copy.get();
        auto& g=c->g;
        for(auto& n:g.zone_n)n=0;
        g.n_cards=0;
        g.st.playing_card=c->target_card=-1;
        Eff e{};e.search=sid;e.pick_range_type=3;
        auto select=[&](){
            SRow rows[MAX_ROWS];
            int n=get_search_card_list(c,&e,g.st.playing_card,rows);
            if(c->unsup)throw Error("zone selection unsupported "+to_string(c->unsup_info));
            std::vector<int> slots;
            for(int i=0;i<n;++i)slots.push_back(rows[i].slot);
            return slots;
        };
        ++scenarios;
        boundary=expect("empty source",select().size(),0);
        auto add=[&](int zone,const Candidate& v){
            int slot=g.n_cards++;
            auto& cd=g.cards[slot];
            cd=Card{};
            cd.number.n=100-slot;
            cd.produce_card_id=v.sid;
            cd.base_upgrade_count=cd.current_upgrade_count=v.level;
            c->res[slot]=Resolved{};
            c->res[slot].row=int(v.compiled-c->M->cards);
            zappend(c,zone,slot);
            return slot;
        };
        const bool reference=pos==8||pos==11;
        const int count=reference?1:std::max(2,limit+1);
        std::vector<int> wanted;
        // The same matching definition appears in every zone, including
        // removed cards. Distinct instance numbers reveal wrong-zone matches.
        for(int z:{Z_HAND,Z_DECK,Z_GRAVE,Z_LOST,Z_HOLD,Z_REMOVE}){
            const bool allowed=pos==2?z==Z_HAND:pos==3?z==Z_DECK:pos==4?z==Z_GRAVE:
                pos==5?z==Z_LOST:pos==6?z!=Z_REMOVE:pos==13?z==Z_HOLD:
                pos==14?(z==Z_DECK||z==Z_GRAVE):pos==15?(z!=Z_LOST&&z!=Z_REMOVE):false;
            if(allowed&&bad)add(z,*bad);
            for(int i=0;i<(allowed?count:1);++i){
                int slot=add(z,good);
                if(allowed)wanted.push_back(slot);
            }
        }
        if(reference){
            ++scenarios;
            negative=expect("missing reference with populated zones",select().size(),0);
            g.st.playing_card=0;c->target_card=1;
            wanted.push_back(pos==8?0:1);
        }
        if(pos==6)std::reverse(wanted.begin(),wanted.end()); // ascending card number
        const int size=limit?std::min(limit,int(wanted.size())):int(wanted.size());
        ++scenarios;
        const auto counted=card_search_count(c,sid);
        if(c->unsup)throw Error("card count unsupported");
        boundary&=expect("filtered and capped count",counted,size);
        std::vector<int> first(wanted.begin(),wanted.begin()+size);
        bool valid=true,varied=false;
        for(uint32_t seed:{1u,32771u,918273645u,3999999973u}){
            g.rng=seed;
            auto selected=select();
            if(!random){
                valid=expect("ordered source instances",selected,first);
                break;
            }
            ++scenarios;
            varied|=selected!=first;
            std::sort(selected.begin(),selected.end());
            valid&=int(selected.size())==size&&std::adjacent_find(selected.begin(),selected.end())==selected.end();
            for(int slot:selected)valid&=std::find(wanted.begin(),wanted.end(),slot)!=wanted.end();
        }
        if(random){
            expect("random subset membership and uniqueness",valid,true);
            boundary&=expect("random ordering changes first selection",varied,true);
        }
        positive=valid&&size>0;
        negative=reference?negative&&valid:valid&&g.n_cards>int(wanted.size());
        if(flag(raw,"isSelf")){
            ++scenarios;
            // Use a different owner and target so resolving the target by
            // mistake cannot satisfy the self-only force-play assertion.
            c->running_tes=0;g.st.n_tes=1;g.st.tes[0].owner_card=0;
            g.st.n_force=0;c->target_card=1;g.st.playing_card=-1;
            e.type=24;
            apply_effect(c,&e,1000);
            if(c->unsup)throw Error("self search unsupported");
            boundary&=expect("self resolves owner instead of target",g.st.n_force==1?int(g.st.force[0]):-1,0);
        }
        if(raw.at("staminaMinMaxType")=="ConditionMinMaxType_MinMax")stamina(p,sr,good);
    }
};
} // namespace SearchCoverage

inline Json CheckSearchCoverage(const Json& data,Json& tests){
    const auto before=tests.size();
    int scenarios=0;
    Json records=Json::array();
    Position p(data.at("tops").at(1));
    auto* c=p.core.get();
    std::vector<SearchCoverage::Candidate> cards;
    std::map<std::pair<string,int>,string> plans;
    for(const auto& raw:data.at("cardMaster")){
        const auto id=str(raw,"id");
        const int up=int(num(raw,"upgradeCount")),sid=p.db.id(id);
        plans[{id,up}]=str(raw,"planType");
        cards.push_back({&raw,card_row(c,sid,up),sid,up});
    }
    const std::map<string,int> positions{{"Hand",2},{"Deck",3},{"Grave",4},{"Lost",5},{"DeckAll",6},
        {"RandomPool",7},{"Playing",8},{"Target",11},{"Hold",13},{"DeckGrave",14},{"NotLost",15}};
    const std::map<string,int> orders{{"Unknown",-1},{"First",1},{"Random",3}};
    for(const auto& raw:data.at("searchMaster")){
        const string id=str(raw,"id");
        SearchCoverage::Trial trial{raw,id,tests,scenarios};
        auto run=[&]()->string{
            const int sid=p.db.id(id);
            const auto* sr=search_row(c,sid);
            if(!sr){trial.detail="search absent from compiled master";return "unmatched";}
            auto suffix=[](const string& s){return s.substr(s.find_last_of('_')+1);};
            auto position=positions.find(suffix(str(raw,"cardPositionType")));
            auto order=orders.find(suffix(str(raw,"orderType")));
            const int limit=int(num(raw,"limitCount"));
            const auto range=str(raw,"staminaMinMaxType");
            // Reserve room for limit+1 hits and a decoy in each source zone.
            if(position==positions.end()||order==orders.end()||limit<0||
               limit>std::min(GKMS_MAX_ZONE,GKMS_MAX_CARDS/6)-2||
               (range!="ConditionMinMaxType_Unknown"&&range!="ConditionMinMaxType_MinMax")||
               raw.at("cardStatusType")!="ProduceCardSearchStatusType_Unknown"||
               raw.at("costType")!="ExamCostType_Unknown"||raw.at("examEffectType")!="ProduceExamEffectType_Unknown"||
               !raw.at("plan4GroupTypes").empty()||flag(raw,"isCustomized")||flag(raw,"isFusionTopOnly")||
               num(raw,"fusionCountMin")||num(raw,"fusionCountMax")||
               raw.at("produceCardPickFusionType")!="ProduceCardPickFusionType_Unknown"){
                trial.detail="unmodelled search condition";return "unsupported";
            }
            trial.expect("search ID, position, order, limit, self",Json::array({p.db.label(sr->id),
                sr->pos,sr->order_type,bool(sr->has_limit),sr->has_limit?sr->limit:0,bool(sr->is_self)}),
                Json::array({id,position->second,order->second,limit>0,limit,flag(raw,"isSelf")}));
            if(position->second==7){
                trial.pool(p,sid,*sr,data.at("poolMaster"),plans);
            }else{
                const SearchCoverage::Candidate* good=nullptr;
                const SearchCoverage::Candidate* bad=nullptr;
                int hits=0,misses=0,mismatches=0,absent=0;
                string example;
                ++scenarios;
                for(const auto& candidate:cards){
                    if(!candidate.compiled){++absent;continue;}
                    Resolved resolved{};
                    resolved.row=int(candidate.compiled-c->M->cards);
                    const bool expected=SearchCoverage::accepts(raw,*candidate.raw,false);
                    const bool actual=search_match(c,sr,&resolved,candidate.sid,candidate.level,0)!=0;
                    if(expected){++hits;if(!good)good=&candidate;}
                    else{++misses;if(!bad)bad=&candidate;}
                    bool match=expected==actual;
                    if(raw.at("effectGroupIds").size()>1){
                        const bool any=SearchCoverage::accepts(raw,*candidate.raw,true);
                        match&=any==bool(search_match(c,sr,&resolved,candidate.sid,candidate.level,1));
                    }
                    if(!match){
                        ++mismatches;
                        if(example.empty())example=" "+str(*candidate.raw,"id")+"/"+to_string(candidate.level);
                    }
                }
                trial.expect("predicate mismatches"+example,mismatches,0);
                if(!good){trial.detail="no positive candidate among available source cards";return "unmatched";}
                trial.zones(p,sid,*sr,position->second,*good,bad,limit,order->second==3);
                if(!trial.failed){
                    trial.detail=str(raw,"cardPositionType")+", "+to_string(hits)+" matches, "+
                        to_string(misses)+" exclusions, example "+str(*good->raw,"id")+"/"+to_string(good->level);
                    if(bad)trial.detail+=", excluded "+str(*bad->raw,"id")+"/"+to_string(bad->level);
                    if(range=="ConditionMinMaxType_MinMax")trial.detail+=", synthetic normal and forced stamina edges";
                }
                if(absent){
                    trial.detail+=", "+to_string(absent)+" card levels missing from compiled master";
                    return "executed";
                }
            }
            if(!trial.positive)return "unmatched";
            return trial.negative&&trial.boundary?"verified":"executed";
        };
        string status;
        try{status=run();}
        catch(const std::exception& ex){status="unsupported";trial.detail=ex.what();}
        if(trial.failed)status="failed";
        records.push_back({{"id",id},{"status",status},{"positive",trial.positive},
                           {"negative",trial.negative},{"boundary",trial.boundary},{"detail",trial.detail}});
    }
    return {{"scenarios",scenarios},{"assertions",tests.size()-before},{"records",std::move(records)}};
}
} // namespace ExamMobile
