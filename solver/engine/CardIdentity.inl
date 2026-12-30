// Per-instance information used only for replay. No plugin-generated number
// or localized label can prove that two copies are interchangeable.
struct CardTraits {
    std::vector<int64_t> values;
    bool anchored=false;
    bool operator==(const CardTraits& other)const {
        return anchored==other.anchored&&values==other.values;
    }

    static CardTraits read(const Core& c,int slot) {
        const auto& g=c.g;
        const auto& x=g.cards[slot];
        const auto& r=c.res[slot];
        CardTraits result;
        auto& v=result.values;
        v.reserve(28+x.n_grows+x.n_support_upgrade_ids+2*x.n_customizes);
        // Capture rule inputs, not just the resulting point or stamina value:
        // temporary and support upgrades can wear off at different times.
        v.insert(v.end(),{x.base_upgrade_count,x.temporary_upgrade_count,x.play_move_position_type,
            x.is_end_turn_lost,x.p4_group,x.play_trigger_id,
            x.has_panic_stamina_fix?x.panic_stamina_fix:NONE,
            x.has_panic_stamina_until_turn?x.panic_stamina_until_turn:NONE,
            x.has_card_status_enchant?x.card_status_enchant:-1,x.enchant_fired,
            x.has_stance_count_base?x.stance_count_base:0,
            int((g.d_move_fired[slot/64]>>(slot%64))&1),r.is_initial,r.cost_add,r.cost_reduce,
            r.cost_pen_reduce,r.cost_fpp_add,r.cost_fpp_reduce,r.lesson_add,r.lesson_count_add,
            x.n_support_upgrade_ids});
        v.insert(v.end(),x.support_upgrade_ids,x.support_upgrade_ids+x.n_support_upgrade_ids);
        v.push_back(x.n_customizes);
        for(int i=0;i<x.n_customizes;++i){v.push_back(x.customize_id[i]);v.push_back(x.customize_count[i]);}
        v.push_back(x.n_grows);
        v.insert(v.end(),x.grows,x.grows+x.n_grows);
        // A card already tied to a specific trigger, fusion or pending action
        // is not a free substitute, even with the same illustration and cost.
        result.anchored=x.fusion_top1!=0||x.force_pays_cost>0;
        for(int i=0;i<g.st.n_tes;++i)if(g.st.tes[i].owner_card==slot){
            result.anchored=true;
            const auto& t=g.st.tes[i];
            v.insert(v.end(),{t.trigger,t.enchant_id,t.limit_count<0?-1:t.limit_count-t.spent_total,
                            t.limit_count_in_turn<0?-1:t.limit_count_in_turn-t.spent_in_turn});
        }
        for(int i=0;i<g.d_n_pending_move;++i)if(g.d_pending_move_slot[i]==slot)result.anchored=true;
        for(int i=0;i<g.st.n_force;++i)if(g.st.force[i]==slot)result.anchored=true;
        return result;
    }
};

static bool interchangeableCards(const Position& p,int first,int other){
    const Core& c=*p.core;
    const auto& g=c.g;
    const auto& st=g.st;
    const auto& chosen=g.cards[first];
    const auto& copy=g.cards[other];
    if(first==other||chosen.number.g||copy.number.g||chosen.produce_card_id!=copy.produce_card_id||
       chosen.current_upgrade_count!=copy.current_upgrade_count)return false;
    const auto& cards=field(p.row,"cards");
    const auto& source=field(cards,to_string(chosen.number.n).c_str());
    const auto& actual=field(cards,to_string(copy.number.n).c_str());
    for(auto card:{&source,&actual})
        if(!card->is_object()||!field(*card,"solverErrors").empty()||num(*card,"fusion",1)>1||
           !field(*card,"fusionChildren").empty())return false;
    auto opening=[&](int number){
        for(int i=0;i<st.n_turn_start_hand_numbers;++i){
            const auto& item=st.turn_start_hand_numbers[i];
            if(!item.g&&item.n==number)return true;
        }
        return false;
    };
    if(opening(copy.number.n)!=opening(chosen.number.n))return false;
    for(const char* key:{"id","playCount","fixed","category","isInitialRaw","isEndTurnLost","costType",
                         "costValueRaw","staminaCostRaw","cardStatus","customizeGrowEffectIdList",
                         "growEffectIdList","affectGrowEffectIdList","supportUpgradeIdList",
                         "produceCardCustomizeIdList","customizeCountList","isGenerated",
                         "customizeOtherSideCountList","customizeOtherSideIdList"})
        if(field(source,key)!=field(actual,key))return false;
    const auto a=CardTraits::read(c,first);
    return !a.anchored&&a==CardTraits::read(c,other);
}

static std::vector<int> interchangeableHand(const Position& p,int firstIndex,const int32_t* legal,int n){
    const auto& g=p.core->g;
    const int first=g.zone[Z_HAND][firstIndex];
    std::vector<int> result;
    for(int i=0;i<g.zone_n[Z_HAND];++i){
        if(i==firstIndex||std::find(legal,legal+n,i)==legal+n)continue;
        const int other=g.zone[Z_HAND][i];
        if(interchangeableCards(p,first,other))result.push_back(g.cards[other].number.n);
    }
    return result;
}

// Confirmation crosses from the UI thread to the replay worker. Keep only
// the source decision and instance IDs, never a view or a Unity object.
struct ModalAnswers {
    struct Group {
        string effect;
        int64_t source=0,minimum=-1,maximum=-1;
        int64_t kind=-1,card=-1,slot=-1;
        std::vector<int> candidates,selected,actual;
    };
    Json key;
    std::vector<Group> groups;
    static Json identify(const Json& view){
        const auto game=num(view,"game",-1),seed=num(view,"seed",-1);
        const auto turn=num(view,"turn",-1),played=num(view,"examCardPlayCount",-1);
        const auto mode=str(view,"mode");
        if(game<=0||seed<0||turn<1||played<0||mode.empty())return nullptr;
        Json stock=Json::array();
        for(const auto& d:field(view,"drinkList"))stock.push_back(str(d,"id"));
        return Json::array({num(view,"session",-1),game,seed,mode,turn,played,stock});
    }
    static bool ids(const Json& values,std::vector<int>& out){
        if(!values.is_array()||values.size()>GKMS_MAX_CARDS)return false;
        for(const auto& id:values){
            if(!id.is_number_integer()||id<=0||id>INT32_MAX)return false;
            out.push_back(id.get<int>());
        }
        std::sort(out.begin(),out.end());
        return std::adjacent_find(out.begin(),out.end())==out.end();
    }
    static bool parse(const Json& row,Group& group){
        group.effect=str(row,"effect");group.source=num(row,"sourceCard");
        group.minimum=num(row,"min",-1);group.maximum=num(row,"max",-1);
        group.kind=num(row,"nextKind",-1);group.card=num(row,"firstCard",-1);group.slot=num(row,"nextSlot",-1);
        return !group.effect.empty()&&ids(field(row,"candidates"),group.candidates)&&
            ids(field(row,"selected"),group.selected)&&
            std::includes(group.candidates.begin(),group.candidates.end(),group.selected.begin(),group.selected.end());
    }
};
static std::mutex modalMutex;
static std::shared_ptr<const ModalAnswers> modalAnswers;
static std::shared_ptr<const ModalAnswers> confirmedSelections(){
    std::lock_guard lock(modalMutex);
    return modalAnswers;
}
void RecordSelection(const Json& view,const Json& group,const std::vector<int>& actualIds){
    auto key=ModalAnswers::identify(view);
    const auto step=num(group,"step",-1);
    ModalAnswers::Group answer;
    const bool valid=!key.is_null()&&step>0&&step<=GK_BIND_SELECTS&&
        (!group.contains("nextKind")||num(group,"nextKind",-1)>=0)&&
        ModalAnswers::parse(group,answer)&&ModalAnswers::ids(Json(actualIds),answer.actual)&&
        answer.actual.size()==answer.selected.size()&&
        std::includes(answer.candidates.begin(),answer.candidates.end(),answer.actual.begin(),answer.actual.end());
    std::lock_guard lock(modalMutex);
    if(!valid||(step!=1&&(!modalAnswers||modalAnswers->key!=key||step!=int64_t(modalAnswers->groups.size())+1))){
        modalAnswers.reset();
        return;
    }
    auto next=step==1?std::make_shared<ModalAnswers>():std::make_shared<ModalAnswers>(*modalAnswers);
    next->key=std::move(key);
    next->groups.push_back(std::move(answer));
    modalAnswers=std::move(next);
}

struct ModalOpening : ModalAnswers {
    std::map<int,std::vector<int>> peers;
    static std::shared_ptr<const ModalOpening> capture(const Position& p,const Json& groups,int kind,int card,int slot){
        auto result=std::make_shared<ModalOpening>();
        result->key=identify(p.row);
        if(result->key.is_null())return {};
        for(const auto& g:groups){
            Group group;
            if(!parse(g,group))return {};
            group.kind=kind;group.card=card;group.slot=slot;
            for(int from:group.selected){
                const auto a=p.slots.find(from);
                if(a==p.slots.end())return {};
                for(int to:group.candidates){
                    if(std::binary_search(group.selected.begin(),group.selected.end(),to))continue;
                    const auto b=p.slots.find(to);
                    if(b==p.slots.end()||!interchangeableCards(p,a->second,b->second))continue;
                    for(int zone:{Z_HAND,Z_DECK,Z_GRAVE,Z_LOST,Z_HOLD,Z_REMOVE}){
                        if(zfind(p.core.get(),zone,a->second)<0||zfind(p.core.get(),zone,b->second)<0)continue;
                        result->peers[from].push_back(to);break;
                    }
                }
            }
            result->groups.push_back(std::move(group));
        }
        if(result->peers.empty())return {};
        return result;
    }
    bool match(const ModalAnswers& confirmed,std::map<int,int>& swaps)const{
        if(key!=confirmed.key||groups.size()!=confirmed.groups.size())return false;
        for(size_t i=0;i<groups.size();++i){
            const auto& a=groups[i];const auto& b=confirmed.groups[i];
            if(a.effect!=b.effect||a.source!=b.source||a.minimum!=b.minimum||a.maximum!=b.maximum||
               a.candidates!=b.candidates||a.selected!=b.selected)return false;
            if((b.kind>=0&&a.kind!=b.kind)||(b.card>0&&a.card!=b.card)||(b.slot>=0&&a.slot!=b.slot))return false;
            for(int from:a.selected){
                if(std::binary_search(b.actual.begin(),b.actual.end(),from))continue;
                const auto it=peers.find(from);
                if(it==peers.end())return false;
                int matched=0;
                for(int to:b.actual){
                    if(std::binary_search(a.selected.begin(),a.selected.end(),to))continue;
                    if(std::find(it->second.begin(),it->second.end(),to)==it->second.end())continue;
                    if(matched)return false; // ambiguous pairing
                    matched=to;
                }
                if(!matched||!bind(swaps,from,matched)||!bind(swaps,matched,from))return false;
            }
        }
        // All prompts on the same action must agree on one permutation.
        for(const auto& g:confirmed.groups){
            auto mapped=g.selected;
            for(auto& n:mapped)if(auto it=swaps.find(n);it!=swaps.end())n=it->second;
            std::sort(mapped.begin(),mapped.end());
            if(mapped!=g.actual)return false;
        }
        return !swaps.empty();
    }
    static bool bind(std::map<int,int>& swaps,int from,int to){
        auto [it,inserted]=swaps.emplace(from,to);
        return inserted||it->second==to;
    }
};
