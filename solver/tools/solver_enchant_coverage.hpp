#pragma once
#include "solver_predicate_cases.hpp"

namespace ExamMobile {
namespace enchant_coverage {

struct Result {
    Json& tests;
    string table,id,detail;
    Json stages={{"install",false},{"trigger",false},{"stack",false},{"expire",false},
                 {"cleanse",nullptr},{"reinstall",false}};
    bool positive=false,negative=false,boundary=false,failed=false,unsupported=false;
    void note(const string& text){
        if(!detail.empty())detail+=" / ";
        detail+=text;
    }
    bool expect(const string& step,int64_t got,int64_t expected){
        bool ok=got==expected;
        tests.push_back({{"case","enchant "+id+" "+step},{"table",table},{"id",id},
                         {"actual",got},{"expected",expected},{"ok",ok}});
        if(!ok){failed=true;note(step+" "+to_string(got)+" vs "+to_string(expected));}
        return ok;
    }
    template<class Run> void probe(const string& step,Run run){
        try{run();}
        catch(const std::exception& e){unsupported=true;note(step+" "+e.what());}
    }
    Json finish()const{
        bool complete=positive&&negative&&boundary;
        for(const auto& v:stages)if(!v.is_null()&&!v.get<bool>())complete=false;
        return {{"table",table},{"id",id},{"status",failed?"failed":unsupported?"unsupported":
                !positive?"unmatched":complete?"verified":"executed"},
                {"positive",positive},{"negative",negative},{"boundary",boundary},{"stages",stages},{"detail",detail}};
    }
};

inline void supported(const Core& c){
    if(c.unsup)throw Error("native "+to_string(c.unsup)+" ("+to_string(c.unsup_info)+")");
}
inline bool matches(const Core& c,int slot,const EnchantRow& en){
    if(slot<0||slot>=c.g.st.n_tes)return false;
    const auto& ts=c.g.st.tes[slot];
    if(ts.enchant_id!=en.id||ts.trigger!=en.trigger||ts.n_effect_ids!=en.n_eff)return false;
    return std::equal(ts.effect_ids,ts.effect_ids+ts.n_effect_ids,c.M->pool32+en.eff_off);
}
inline int active(const Core& c,int id){
    const auto& s=c.g.st;
    return int(std::count(s.active_enchants,s.active_enchants+s.n_active_enchants,id));
}
inline void installAndExpire(Result& result,Core* c,const EnchantRow& en,const Eff* cleanse){
    auto& s=c->g.st;
    const int i=s.n_tes;
    install_trigger(c,en.id,1,1,1,1,1);
    supported(*c);
    result.stages["install"]=result.expect("binding and ordered effect IDs",
        s.n_tes==i+1&&matches(*c,i,en)&&active(*c,en.id)==1&&s.tes[i].remaining_turns==1,1);
    if(!cleanse||active_debuff_count(c)!=1)throw Error("missing cleanse control");
    apply_effect(c,cleanse,1000);
    supported(*c);
    // Recovery removes a debuff. It is not a removal API for trigger effects.
    result.stages["cleansePreserves"]=result.expect("cleanse removes only control",
        active_debuff_count(c)==0&&matches(*c,i,en)&&active(*c,en.id)==1,1);
    state_end_turn(c,0,1000,0);
    supported(*c);
    const bool gone=!active(*c,en.id)&&std::none_of(s.tes,s.tes+s.n_tes,
        [&](const TES& ts){return ts.enchant_id==en.id;});
    result.stages["expire"]=result.expect("one-turn instance removed",gone,1);
    const int next=s.n_tes;
    install_trigger(c,en.id,1,1,1,1,1);
    supported(*c);
    const bool fresh=matches(*c,next,en)&&s.tes[next].spent_total==0&&s.tes[next].spent_in_turn==0
        &&s.tes[next].phase_count==0&&s.tes[next].remaining_turns==1&&active(*c,en.id)==1;
    result.stages["reinstall"]=result.expect("fresh binding after expiry",fresh,1);
}

inline void sourceInstall(Result& result,Core* c,const EnchantRow& en,const std::vector<const Eff*>& sources){
    if(sources.empty()){result.stages["sourceInstall"]=nullptr;result.note("直接安装");return;}
    auto& s=c->g.st;
    s.playing_card=zget(c,Z_HAND,0);
    const int from=s.n_tes;
    int bound=0;
    for(const Eff* e:sources){
        const int i=s.n_tes;
        apply_effect(c,e,1000);
        supported(*c);
        if(s.n_tes!=i+1||!matches(*c,i,en))continue;
        const TES& ts=s.tes[i];
        int64_t limit=e->has_count&&e->count>0?e->count:-1;
        int64_t duration=e->has_turn&&(e->turn>0||(e->type==22&&e->turn==0))?e->turn:NONE;
        int64_t perTurn=e->type==219&&e->has_v1&&e->v1>0?e->v1:-1;
        if(ts.limit_count!=limit||ts.remaining_turns!=duration||ts.limit_count_in_turn!=perTurn)continue;
        if(e->type==219&&(!ts.is_encore||ts.owner_card!=s.playing_card))continue;
        ++bound;
    }
    result.stages["sourceInstall"]=result.expect("effect 22/219 bindings",bound,sources.size());
    result.note("原表施加效果 "+to_string(s.n_tes-from));
}

struct Logged {
    std::unique_ptr<BindLog> log=std::make_unique<BindLog>();
    std::array<BindTrace,256> rows{};
    void reset(Core* c){
        c->blog=log.get();
        log->trace=rows.data();log->trace_cap=int(rows.size());
        log->n_events=log->n_selects=log->overflow=log->trace_n=log->trace_overflow=log->trace_mode=0;
    }
    int count(const Core& c,const EnchantRow& en)const{
        if(log->overflow||log->trace_overflow)throw Error("trace overflow");
        if(en.n_eff<1)throw Error("empty effect list");
        int n=0;
        for(int i=0;i<log->trace_n;++i){
            const auto& r=rows[i];
            if(r.kind!=1||r.source!=en.id||r.effect<0)continue;
            const auto* ids=c.M->pool32+en.eff_off;
            // A derived lesson can reuse its parent's ID (e.g. effect 56
            // dispatching type 1). Only the original ID/type pair is a link.
            if(std::find(ids,ids+en.n_eff,r.effect)==ids+en.n_eff)continue;
            const Eff* link=eff_ptr(&c,r.effect);
            if(!link||link->type!=r.type)continue;
            if(!r.indirect||r.effect!=ids[n%en.n_eff])return -1;
            ++n;
        }
        return n;
    }
};

inline void issue(Core* c,const TriggerCase& tc,int64_t event){
    if(tc.phase==52||tc.phase==53)count_up_interval_body(c,tc.effectType,1000);
    else dispatch(c,tc.phase,tc.pc(),event,1000);
    supported(*c);
}

inline void exerciseTrigger(Result& result,Position& p,const EnchantRow& en,Core* blocked,Logged& trace,int owner){
    auto c=p.core.get();
    const auto* tr=trig_row(c,en.trigger);
    if(!tr||tr->n_phase!=1)throw Error("unresolved trigger phase");
    if(tr->lesson_type==3)result.note("使用 SP 歌唱课的实际课程类型");
    TriggerCase tc{};
    if(!PrepareTriggerCase(p,tr,tc)){result.note("未构造满足条件的局面");return;}
    c=p.core.get();
    supported(*c);
    auto& s=c->g.st;
    if(tc.pc()&&tc.pc()->slot>=0&&tr->search>=0)c->target_card=tc.pc()->slot;
    const int i=s.n_tes;
    int64_t event=tc.value;
    if((tc.phase==13||tc.phase==34)&&!event)event=10; // Any status type, use an actual focus change.
    for(int j=0;j<2;++j){
        install_trigger(c,en.id,j+1,1,1,1,1);
        supported(*c);
        if(!matches(*c,i+j,en)){result.expect("second binding",0,1);return;}
        auto& ts=s.tes[i+j];
        if(owner>=0){ts.owner_card=owner;ts.is_encore=1;}
        if(tc.phase==23||tc.phase==25)ts.phase_count=tc.value;
        if(tc.phase==35||tc.phase==59)ts.phase_count=std::max<int64_t>(0,tc.value-1);
        if(tc.phase==44){ts.has_interval44=1;ts.interval44_count=tc.value;}
        if(tc.phase==52)ts.interval52_count=std::max<int64_t>(0,tc.value-1);
        if(tc.phase==53)ts.interval53_count=std::max<int64_t>(0,tc.value-1);
        if(tc.phase==21||tc.phase==22||tc.phase==42||tc.phase==43)event=tc.value+ts.interval22_origin;
    }
    // Same event and preconditions on both branches. The first blocked copy
    // has no global charges left, the second has used its per-turn charge.
    core_copy(blocked,c);
    auto* b=blocked->g.st.tes+i;
    b[0].spent_total=1;
    b[1].spent_total=b[1].spent_in_turn=1;
    trace.reset(blocked);
    issue(blocked,tc,event);
    const bool idle=b[0].spent_total==1&&b[0].spent_in_turn==0&&b[1].spent_total==1&&b[1].spent_in_turn==1;
    result.negative=result.expect("blocked copies emit no effects",trace.count(*blocked,en),0)&&idle;
    result.expect("blocked counters unchanged",idle,1);
    trace.reset(c);
    issue(c,tc,event);
    const int n=trace.count(*c,en);
    auto fired=[&](int k){return s.tes[k].spent_total==1&&s.tes[k].spent_in_turn==1;};
    if(n==0&&!fired(i)&&!fired(i+1)){
        result.note("阶段 "+to_string(tc.phase)+" 未命中");return;
    }
    result.positive=n>=en.n_eff&&fired(i);
    const bool ordered=result.expect("ordered effect calls for two instances",n,2*en.n_eff);
    const bool spent=result.expect("both instances spent independently",int(fired(i))+int(fired(i+1)),2);
    result.stages["trigger"]=result.positive;
    result.stages["stack"]=ordered&&spent;
    result.boundary=ordered&&spent&&result.negative;
}

// The portable card descriptor has one enchant, not a timed list. Drive its
// actual event handler and verify every appended grow and its resolved numbers.
using Values=std::array<int64_t,6>;
inline Values stats(const Resolved& r){
    return {r.lesson_add,r.lesson_count_add,res_get(r.n_va,r.va_t,r.va_v,3),
            r.cost_add,r.cost_pen_reduce,r.cost_fpp_add};
}
inline void exerciseCard(Result& result,Position& p,const CardEnchantRow& spec,const Eff* cleanse){
    auto c=p.core.get();auto& s=c->g.st;
    const auto& m=*c->M;
    result.stages["expire"]=nullptr;
    result.stages["reinstall"]=nullptr;
    if(spec.limit==1)result.stages["stack"]=nullptr;
    const auto* t=trig_row(c,spec.trigger);
    if(!t||t->n_phase!=1||!spec.n_grow)throw Error("missing card trigger or grows");
    const CardRow* holder=nullptr;
    int grow=-1;
    for(int i=0;i<m.n_cards&&!holder;++i)if(m.cards[i].status_enchant==spec.id)holder=m.cards+i;
    if(!holder){
        for(int i=0;i<m.n_grows;++i)if(m.grows[i].type==35&&m.grows[i].status_enchant==spec.id){
            grow=m.grows[i].id;break;
        }
        if(grow<0)throw Error("missing card or growth source");
        holder=rrow(c,&c->res[zget(c,Z_HAND,0)]);
    }
    const int slot=new_card(c,holder->id,holder->upg);
    if(slot<0||c->unsup)throw Error("cannot create holder");
    zappend(c,Z_DECK,slot);
    if(grow>=0)append_card_grows(c,slot,&grow,1);
    supported(*c);
    auto& cd=c->g.cards[slot];
    result.note(grow>=0?"原表成长挂载，合成载体":"原表持有卡");
    result.note("卡牌附魔无独立回合期限及净化入口");
    const bool bound=cd.has_card_status_enchant&&cd.card_status_enchant==spec.id&&c->res[slot].status_enchant==spec.id;
    result.stages["install"]=result.expect("card binding",bound,1);
    if(!bound)return;
    if(!cleanse||active_debuff_count(c)!=1)throw Error("missing card cleanse control");
    apply_effect(c,cleanse,1000);
    supported(*c);
    result.stages["cleansePreserves"]=result.expect("card survives debuff recovery",
        active_debuff_count(c)==0&&cd.has_card_status_enchant&&cd.card_status_enchant==spec.id,1);
    TriggerCase tc{};
    if(!PrepareTriggerCase(p,t,tc)){result.note("未构造卡牌触发条件");return;}
    const auto* search=search_row(c,t->search);
    const bool self=search&&search->is_self;
    const int other=zget(c,Z_HAND,0);
    const auto initial=stats(c->res[slot]);
    const int startGrows=cd.n_grows;
    const int64_t step=t->n_pval?std::max<int64_t>(1,P64(c,t->pval_off)[0]):1;
    if(step>128||spec.limit>GKMS_MAX_GROWS)throw Error("card event range");
    Values delta{};
    for(int j=0;j<spec.n_grow;++j){
        const int ix=BY(c,6,m.pool32[spec.grow_off+j]);
        if(ix<0)throw Error("missing grow");
        const auto& g=m.grows[ix];
        const int k=g.type==1?0:g.type==3?1:g.type==5?2:g.type==13?3:g.type==14?4:g.type==49?5:-1;
        if(k<0)throw Error("unverified grow type "+to_string(g.type));
        delta[k]+=g.value;
    }
    auto event=[&](bool hit){
        s.playing_card=-1;
        if(tc.phase==3||tc.phase==23){
            const int playing=hit?(self?slot:tc.card.slot):other;
            if(playing<0)throw Error("missing event card");
            CardView v{};v.slot=playing;resolved_copy(&v.r,&c->res[playing]);
            s.playing_card=playing;
            if(tc.phase==3)card_enchant_after_play(c,&v);
            else card_enchant_play_interval(c,&v);
        }else if(tc.phase==13){
            card_enchant_on_status_change(c,hit?tc.effectType:tc.effectType==10?31:10);
        }else if(tc.phase==35){
            if(hit)++s.direct_stance_change_count;
            card_enchant_on_stance_change(c,GK_STANCE_CONCENTRATION,int(hit));
        }else if(tc.phase==37||tc.phase==38||tc.phase==39){
            const int stance=tc.phase==37?GK_STANCE_CONCENTRATION:tc.phase==38?GK_STANCE_PRESERVATION:GK_STANCE_FULL_POWER;
            card_enchant_on_stance_change(c,hit?stance:stance==GK_STANCE_CONCENTRATION?GK_STANCE_PRESERVATION:GK_STANCE_CONCENTRATION,1);
        }else throw Error("card phase "+to_string(tc.phase));
        supported(*c);
    };
    event(false);
    result.negative=result.expect("other event leaves holder unchanged",
        !cd.enchant_fired&&cd.n_grows==startGrows&&stats(c->res[slot])==initial,1);
    const int cycles=spec.limit<0?2:int(spec.limit)+1;
    const int period=tc.phase==23?int(step):tc.phase==35?int(step/(step%2?1:2)):1;
    bool timed=true,ordered=true,numeric=true;
    for(int n=1;n<=cycles;++n){
        const int wanted=spec.limit<0?n:std::min(n,int(spec.limit));
        for(int j=1;j<=period;++j){
            const auto last=cd.enchant_fired;
            event(true);
            if(j<period&&cd.enchant_fired!=last)timed=false;
        }
        if(n==1)result.positive=cd.enchant_fired>0;
        if(!result.positive){result.note("卡牌事件未触发");return;}
        timed&=cd.enchant_fired==wanted;
        ordered&=cd.n_grows==startGrows+spec.n_grow*wanted;
        for(int i=startGrows;i<cd.n_grows;++i)
            ordered&=cd.grows[i]==m.pool32[spec.grow_off+(i-startGrows)%spec.n_grow];
        auto now=stats(c->res[slot]);
        for(size_t k=0;k<now.size();++k)numeric&=now[k]==initial[k]+wanted*delta[k];
    }
    result.stages["trigger"]=result.expect("growth order",ordered,1);
    const bool resolved=result.expect("resolved growth deltas",numeric,1);
    if(spec.limit!=1)result.stages["stack"]=resolved&&ordered&&cd.enchant_fired>=2;
    result.boundary=result.expect(spec.limit<0?"two unrestricted cycles":"trigger through cap plus one",timed,1);
}

} // namespace enchant_coverage

inline Json CheckEnchantCoverage(const Json& data,Json& tests){
    using namespace enchant_coverage;
    const auto before=tests.size();
    Json row=data.at("tops").at(1);
    for(auto k:{"settingId","refineMissions","refineSectionNumber","auditionNpcDataList"})row.erase(k);
    row.update({{"mode","Tower"},{"turn",2},{"planType",3},{"judgeParameter",0},
                {"currentParameterType",1},{"stamina",50},{"maxStamina",50},
                {"hand",{1,2}},{"deck",{3,4,5,6}},{"grave",{7}},{"hold",{8}},{"lost",{9}},
                {"cards",Json::object()},{"statusList",Json::array()},{"currentTurnHandCardList",Json::array()}});
    for(int i=1;i<=9;++i){
        const string id=i%2?"p_card-00-act-0_001":"p_card-00-men-0_003";
        row["cards"][to_string(i)]={{"id",id},{"up",0}};
        if(i<=2)row["currentTurnHandCardList"].push_back({{"id",id},{"upgradeCount",0}});
    }
    Json control=row;
    control["statusList"].push_back({{"class","BlockAddDownStatusEffect"},{"uid",1},{"isTurnLimited",false},{"turn",-1}});
    Position base(row),debuff(control);
    const auto& m=*base.core->M;
    const auto* cleanse=eff_ptr(base.core.get(),base.db.id("e_effect-exam_debuff_recover-0001"));
    std::unordered_map<int,std::vector<const Eff*>> installers;
    for(int i=0;i<m.n_effects;++i){
        const auto* e=m.effects+i;
        if((e->type==22||e->type==219)&&e->enchant>=0)installers[e->enchant].push_back(e);
    }
    auto scratch=std::make_unique<Core>();
    Logged trace;
    Json records=Json::array();
    for(int i=0;i<m.n_enchants;++i){
        const auto& en=m.enchants[i];
        Result result{tests,"enchants",base.db.label(en.id)};
        result.note("合成双实例、整场与回合上限、一回合期限，净化仅移除对照负面");
        const auto& sources=installers[en.id];
        result.probe("install",[&]{
            core_copy(scratch.get(),base.core.get());
            sourceInstall(result,scratch.get(),en,sources);
        });
        result.probe("duration",[&]{
            core_copy(scratch.get(),debuff.core.get());
            installAndExpire(result,scratch.get(),en,cleanse);
        });
        result.probe("trigger",[&]{
            Position p(row);
            int owner=-1;
            for(auto e:sources)if(e->type==219){
                for(int k=0;k<m.n_cards&&owner<0;++k){
                    const auto& card=m.cards[k];
                    for(int j=0;j<card.n_link;++j)if(m.links[card.link_off+j].effect==e->id){
                        owner=new_card(p.core.get(),card.id,card.upg);
                        if(owner<0||p.core->unsup)throw Error("cannot create Encore owner");
                        zappend(p.core.get(),Z_LOST,owner);
                        break;
                    }
                }
                if(owner<0)throw Error("missing Encore owner");
                break;
            }
            exerciseTrigger(result,p,en,scratch.get(),trace,owner);
        });
        records.push_back(result.finish());
    }
    for(int i=0;i<m.n_card_enchants;++i){
        const auto& spec=m.card_enchants[i];
        Result result{tests,"card_enchants",base.db.label(spec.id)};
        result.probe("card",[&]{
            Position p(control);
            exerciseCard(result,p,spec,cleanse);
        });
        records.push_back(result.finish());
    }
    return {{"scenarios",records.size()},{"assertions",tests.size()-before},{"records",std::move(records)}};
}
} // namespace ExamMobile
