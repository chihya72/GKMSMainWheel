#pragma once
// Offline fixtures only. No predicate, search or trigger evaluator is used to
// decide which side of a boundary an input is meant to be on.
namespace ExamMobile {
struct TriggerCase {
    int phase=0, effectType=0;
    int64_t value=0;
    CardView card{};
    const CardView* pc() const {return card.slot>=0?&card:nullptr;}
};

namespace PredicateCases {
// Inspect the unmodified master rows. The native matcher sees a resolved
// instance instead, so bugs in card resolution or matching remain visible.
inline bool accepts(const Core* c,const SearchRow& q,const CardRow& r) {
    auto contains=[](const auto* a,int n,auto v){return std::find(a,a+n,v)!=a+n;};
    if(q.n_card&&!contains(P32(c,q.card_off),q.n_card,r.id))return false;
    if(q.n_cat&&!contains(P64(c,q.cat_off),q.n_cat,r.category))return false;
    if(q.n_rar&&!contains(P64(c,q.rar_off),q.n_rar,r.rarity))return false;
    if(q.n_upg&&!contains(P64(c,q.upg_off),q.n_upg,r.upg))return false;
    if(q.plan>=0&&r.plan!=q.plan)return false;
    if(q.tag>=0&&r.tag!=q.tag)return false;
    if(q.n_eg&&!contains(P32(c,r.eg_off),r.n_eg,*P32(c,q.eg_off)))return false;
    const auto cost=r.has_force&&r.force?r.force:r.has_stamina?r.stamina:0;
    return !(q.has_stmin&&cost<q.stmin)&&!(q.has_stmax&&cost>q.stmax);
}
inline const CardRow* example(const Core* c,const SearchRow& q,bool match,const SearchRow* exclude=nullptr) {
    if(q.n_eg>1||q.sy||q.pool>=0)return nullptr;
    for(int i=0;i<c->M->n_cards;++i){
        const auto& row=c->M->cards[i];
        if(accepts(c,q,row)==match&&(!exclude||!accepts(c,*exclude,row)))return &row;
    }
    return nullptr;
}
inline bool prepareCard(Core* c,const SearchRow& q,CardView& view,bool match,const SearchRow* exclude=nullptr) {
    const auto* row=example(c,q,match,exclude);
    if(!row)return false;
    view.slot=new_card(c,row->id,row->upg);
    if(view.slot<0||c->unsup)return false;
    zappend(c,Z_HAND,view.slot);
    resolved_copy(&view.r,&c->res[view.slot]);
    return !c->unsup;
}
inline bool fillZone(Core* c,int32_t sid,int64_t count) {
    const auto* q=search_row(c,sid);
    if(!q||count<0||count>GKMS_MAX_CARDS-c->g.n_cards||(q->has_limit&&q->limit<count))return false;
    const auto* row=example(c,*q,true);
    if(!row)return false;
    int zone;
    switch(q->pos){
    case 2:zone=Z_HAND;break;
    case 3:case 6:case 14:case 15:zone=Z_DECK;break;
    case 4:zone=Z_GRAVE;break;
    case 5:zone=Z_LOST;break;
    case 13:zone=Z_HOLD;break;
    default:return false;
    }
    // Exclude every existing match from this query. Keep nonmatches as
    // distractors, including the hand used by the separate play condition.
    for(int z:{Z_HAND,Z_DECK,Z_GRAVE,Z_LOST,Z_HOLD}){
        if(z!=zone&&q->pos!=6&&!(q->pos==15&&z!=Z_LOST)&&!(q->pos==14&&z==Z_GRAVE))continue;
        for(int i=zlen(c,z)-1;i>=0;--i){
            const auto& cd=c->g.cards[zget(c,z,i)];
            const auto* r=card_row(c,cd.produce_card_id,cd.current_upgrade_count);
            if(!r)return false;
            if(accepts(c,*q,*r))zappend(c,Z_REMOVE,zpop(c,z,i));
        }
    }
    for(int64_t i=0;i<count;++i){
        const int slot=new_card(c,row->id,row->upg);
        if(slot<0||c->unsup)return false;
        zappend(c,q->pos==14&&i%2?Z_GRAVE:zone,slot);
    }
    return !c->unsup;
}
inline int32_t fieldSearch(const Core* c,const TriggerRow* t,int i) {
    // Both the positional master array (including blank placeholders) and
    // a packed array containing only the searches occur in exported data.
    if(P64(c,t->fst_off)[i]!=51)return -1;
    int k=t->n_fss==t->n_fst?i:int(std::count(P64(c,t->fst_off),P64(c,t->fst_off)+i,51));
    return k<t->n_fss?P32(c,t->fss_off)[k]:-1;
}
inline bool negated(const Core* c,const TriggerRow* t,int i) {
    return i<t->n_fsc&&P64(c,t->fsc_off)[i]==1;
}
} // namespace PredicateCases

// With delta=0, neg=false sets the closest passing value of the base
// comparison and neg=true the adjacent failing value, before applying NOT.
inline bool PrepareTriggerField(Position& p,int type,int64_t v,bool neg,int32_t search,int delta=0) {
    auto* c=p.core.get();
    auto& s=c->g.st;
    const auto lower=v-int(neg)+delta,upper=v+int(neg)+delta;
    const bool present=(!neg)!=(delta!=0);
    switch(type){
    case 1:s.parameter_buff_remaining=present?1:0;break;
    case 4:case 5:s.max_stamina=1000;s.stamina=type==4?lower:upper;break;
    case 9:s.stamina_consumption_down=present;break;
    case 11:case 12:case 13:
        s.idol_status_type=(!v&&!present)?GK_STANCE_NONE:type==11?GK_STANCE_CONCENTRATION:
            type==12?GK_STANCE_PRESERVATION:GK_STANCE_FULL_POWER;
        s.idol_status_step_count=v?lower:int(present);
        break;
    case 18:s.block=present?0:1;break;
    case 19:case 20:s.last_played_card_category=(type==19)==present?2:1;break;
    case 22:s.turn=c->g.s_turn=lower+1;break;
    case 27:case 28:{
        const auto scale=c->M->setting_score_threshold_multiple;
        if(scale<=0)return false;
        const auto target=v*1000;
        s.score=type==27?(target+scale-1)/scale-int(neg)+delta:target/scale+int(neg)+delta;
        break;
    }
    case 33:s.lesson_buff=lower;break;
    case 34:s.block=lower;break;
    case 35:s.review=lower;break;
    case 38:s.parameter_buff_remaining=lower;break;
    case 41:s.extra_turns=0;s.limit_turn=s.turn+upper-1;break;
    case 42:s.aggressive=lower;break;
    case 44:s.full_power_point=lower;break;
    case 45:s.full_power_point_sum=lower;break;
    case 46:s.idol_status_type=present?GK_STANCE_NONE:GK_STANCE_CONCENTRATION;break;
    case 47:s.stance_change_count=lower;break;
    case 48:s.concentration_change_count=lower;break;
    case 49:s.preservation_change_count=lower;break;
    case 50:s.full_power_change_count=lower;break;
    case 51:return PredicateCases::fillZone(c,search,lower);
    case 53:s.parameter_buff_multiple_fresh_turn=NONE;
        s.parameter_buff_multiple_until_turn=lower?s.turn+lower-1:NONE;break;
    case 55:{
        if(lower<0||lower>GKMS_MAX_TES)return false;
        const auto* item=ench_row(c,p.db.id("enchant-p_card-01-men-2_038-enc01"));
        if(!item)return false;
        s.n_tes=int(lower);
        for(int i=0;i<s.n_tes;++i){
            auto& e=s.tes[i];e=TES{};
            e.enchant_id=item->id;e.trigger=item->trigger;
            e.remaining_turns=1;e.limit_count=e.limit_count_in_turn=-1;e.owner_card=-1;
        }
        rebuild_tes_index(c);
        break;
    }
    case 56:s.turn_play_count=lower;break;
    case 58:
        if(lower<0||lower>5)return false;
        s.block_restriction=lower>=1;s.slump=lower>=2;s.stamina_consumption_add=lower>=3;
        s.stamina_recover_restriction=lower>=4;s.gimmick_parameter_debuff=lower>=5;
        break;
    case 60:s.turn_consumed_stamina=lower;c->missing_consumption_turn=NONE;break;
    case 61:s.score_vocal=lower;break;
    case 62:s.score_dance=lower;break;
    case 63:s.score_visual=lower;break;
    default:return false;
    }
    return !c->unsup;
}

inline bool PrepareTriggerCase(Position& p,const TriggerRow* t,TriggerCase& tc,int phaseIndex=0) {
    if(!t||phaseIndex<0||phaseIndex>=t->n_phase||t->n_pval>1)return false;
    auto* c=p.core.get();
    auto& s=c->g.st;
    tc.phase=int(P64(c,t->phase_off)[phaseIndex]);
    const int64_t step=t->n_pval?P64(c,t->pval_off)[0]:0;
    tc.effectType=t->n_etype?int(P64(c,t->etype_off)[0]):0;
    tc.value=step;
    if(tc.phase==13||tc.phase==34){
        tc.value=tc.effectType;
        if(tc.phase==13){c->sc_diff_valid=1;c->sc_diff=std::max<int64_t>(1,step);}
    }else if(tc.phase==37||tc.phase==38)tc.value=step?step:0x101;
    if(t->lesson_type>=0){
        s.has_oikomi_threshold=0;
        if(t->lesson_type==3)c->lesson_step_type=2;
        else if(t->lesson_type>=5&&t->lesson_type<=7)s.current_parameter_type=t->lesson_type-4;
        else return false;
    }
    const SearchRow* counted=nullptr;
    for(int i=0;i<t->n_fst;++i){
        const int sid=PredicateCases::fieldSearch(c,t,i);
        // The event card is also in hand. It must not add an extra hit
        // to a separate hand/deck-wide card count at its exact boundary.
        if(const auto* q=search_row(c,sid);q&&(q->pos==2||q->pos==6||q->pos==15))counted=q;
        if(!PrepareTriggerField(p,int(P64(c,t->fst_off)[i]),i<t->n_fsv?P64(c,t->fsv_off)[i]:0,
             PredicateCases::negated(c,t,i),sid))return false;
    }
    if(t->search>=0){
        const auto* q=search_row(c,t->search);
        return q&&PredicateCases::prepareCard(c,*q,tc.card,true,counted);
    }
    tc.card.slot=zlen(c,Z_HAND)?zget(c,Z_HAND,0):-1;
    if(tc.card.slot>=0)resolved_copy(&tc.card.r,&c->res[tc.card.slot]);
    return !c->unsup;
}
} // namespace ExamMobile
