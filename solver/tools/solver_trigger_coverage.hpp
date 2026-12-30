#pragma once
#include "solver_predicate_cases.hpp"

namespace ExamMobile {
inline Json CheckTriggerCoverage(const Json& data,Json& tests) {
    const auto start=tests.size();
    Position p(data.at("tops").at(1));
    auto* c=p.core.get();
    const auto& m=*c->M;
    const auto seed=std::make_unique<Core>(*c);
    auto passing=std::make_unique<Core>();
    Json records=Json::array();
    int scenarios=0;
    for(int index=0;index<m.n_triggers;++index){
        const auto* t=m.triggers+index;
        const auto& id=p.db.label(t->id);
        const bool mission=id.starts_with("e_trigger-refine_plan1-exam_mission-");
        bool positive=false,negative=false,boundary=false,failed=false,unsupported=false,partial=false;
        string detail;
        auto note=[&](const string& msg){
            if(!detail.empty())detail+=", ";
            detail+=msg;
        };
        auto expect=[&](const string& name,int64_t actual,int64_t expected){
            if(c->unsup){
                unsupported=true;
                throw Error(name+" unsupported "+to_string(c->unsup)+"/"+to_string(c->unsup_info));
            }
            tests.push_back({{"case","trigger "+name},{"table","triggers"},{"id",id},
                             {"actual",actual},{"expected",expected},{"ok",actual==expected}});
            if(actual!=expected){failed=true;note(name);}
        };
        try{
            if(!t->n_phase)throw Error("no phase");
            for(int k=0;k<t->n_phase;++k){
                *c=*seed;
                TriggerCase tc{};
                if(!PrepareTriggerCase(p,t,tc,k))throw Error("cannot construct master predicate");
                const int ph=tc.phase;
                const int64_t step=t->n_pval?P64(c,t->pval_off)[0]:0;
                note("phase "+to_string(ph));
                if(step)note("value "+to_string(step));
                if(t->n_fst>1)note("AND");
                if(t->search>=0)note("card");
                if(t->lesson_type>=0)note("lesson "+to_string(t->lesson_type));
                if(t->lesson_type==3)note("SP 课程及追课达标反例");
                for(int i=0;i<t->n_fst;++i){
                    const auto v=i<t->n_fsv?P64(c,t->fsv_off)[i]:0;
                    note(string(PredicateCases::negated(c,t,i)?"NOT ":"")+"field "+
                         to_string(P64(c,t->fst_off)[i])+"("+to_string(v)+")");
                }
                *passing=*c;
                auto& s=c->g.st;
                // Exercise the phase selector with a charge-only TES. Real
                // Refine conditions use the mission counter, and phase 999
                // denotes a standalone predicate, never a scheduled event.
                auto run=[&](const string& name,int phase,const CardView* card,int64_t value,bool wanted,bool edge){
                    ++scenarios;
                    int got=trig_has_phase(c,t,phase)&&trigger_condition_matches(c,t,card,value,phase,0);
                    expect(name,got,wanted);
                    int observed=got;
                    if(mission){
                        s.n_missions=1;s.mission_trigger[0]=t->id;s.mission_hits[0]=0;
                        count_missions(c,phase,card,value);
                        observed=s.mission_hits[0];
                        expect(name+" mission count",observed,wanted);
                    }else if(ph==999){
                        if(phase==ph){
                            Snap snap{};snap_take(c,&snap);
                            observed=field_status_ok(c,t,&snap);
                            expect(name+" play condition",observed,wanted);
                        }
                    }else{
                        if(s.n_tes>=GKMS_MAX_TES)throw Error("no free trigger slot");
                        const int slot=s.n_tes++;
                        auto& te=s.tes[slot];te=TES{};
                        te.trigger=t->id;te.remaining_turns=1;te.owner_card=-1;te.enchant_id=-1;
                        te.limit_count=te.limit_count_in_turn=-1;
                        te.phase_count=value-(phase==35||phase==59);
                        te.has_interval44=1;te.interval44_count=value;
                        rebuild_tes_index(c);
                        int16_t selected[MAX_SEL];
                        int n=select_triggers(c,phase,card,value,selected);
                        observed=int(std::count(selected,selected+n,slot));
                        expect(name+" selected",observed,wanted);
                        --s.n_tes;
                        rebuild_tes_index(c);
                    }
                    if(got==int(wanted)&&observed==int(wanted)){
                        if(wanted)positive=true;
                        else negative=true;
                        if(edge)boundary=true;
                    }
                };
                auto test=[&](const string& name,bool wanted,bool edge=true){
                    run(name,ph,tc.pc(),tc.value,wanted,edge);
                };
                auto at=[&](const string& name,int64_t v,bool wanted){
                    run(name,ph,tc.pc(),v,wanted,true);
                };
                test("all conditions",true,false);
                int other=ph==5?4:5;
                while(std::find(P64(c,t->phase_off),P64(c,t->phase_off)+t->n_phase,other)
                      !=P64(c,t->phase_off)+t->n_phase)++other;
                run("other phase",other,tc.pc(),tc.value,false,false);

                // Invert one conjunct at a time. The other fields, card,
                // event value and lesson type stay at their passing values.
                for(int i=0;i<t->n_fst;++i){
                    *c=*passing;
                    int type=int(P64(c,t->fst_off)[i]);
                    auto v=i<t->n_fsv?P64(c,t->fsv_off)[i]:0;
                    bool neg=PredicateCases::negated(c,t,i);
                    auto sid=PredicateCases::fieldSearch(c,t,i);
                    string key="field "+to_string(i)+" type "+to_string(type);
                    Snap snap{};
                    if(type==51){
                        Resolved play{};play.n_play=1;play.play[0].trigger=t->id;
                        snap_take(c,&snap);
                        snap_card_searches(c,&snap,&play);
                        expect(key+" cached",snap.n_sc,1);
                        if(snap.n_sc==1){
                            expect(key+" search id",snap.sc_id[0],sid);
                            expect(key+" before",snap.sc_n[0],v-int(neg));
                        }
                    }
                    auto compact=[&](bool want){
                        if(type!=51||i==0||t->n_fss!=t->n_fst)return;
                        // Legacy tables store just the search ID, without
                        // empty placeholders for earlier non-search fields.
                        auto copy=*t;copy.fss_off+=i;copy.n_fss-=i;
                        expect(key+" compact layout",field_statuses_hold(c,&copy),want);
                    };
                    compact(true);
                    if(!PrepareTriggerField(p,type,v,!neg,sid))throw Error(key+" cannot invert");
                    test(key+" inverse",false);
                    compact(false);
                    if(type==51){
                        expect(key+" after",card_search_count(c,sid),v-int(!neg));
                        expect(key+" pre-play snapshot",field_status_ok(c,t,&snap),1);
                    }
                    // Distinguish an inclusive range from equality. Some
                    // cutoffs are already the endpoint of a valid domain.
                    const bool upper=type==5||type==28||type==41;
                    bool interior=type==4?v<1000:type==5?v>0:type==41?v>1:
                        type==22||type==27||type==28||(type>=33&&type<=35)||type==38||
                        type==42||type==44||type==45||(type>=47&&type<=51)||type==53||
                        type==55||type==56||type==58||(type>=60&&type<=63);
                    if(type==51){
                        const auto* q=search_row(c,sid);
                        if(q&&q->has_limit&&q->limit<=v)interior=false;
                    }
                    if(interior){
                        *c=*passing;
                        if(!PrepareTriggerField(p,type,v,false,sid,upper?-1:1))
                            throw Error(key+" cannot set interior");
                        test(key+" inside range",!neg);
                    }
                    if(type==1){
                        // ParameterBuff tests presence, while ParameterBuffUp
                        // (38) compares the remaining duration.
                        *c=*passing;s.parameter_buff_remaining=std::max<int64_t>(v,2);
                        test(key+" multiple turns",!neg);
                    }
                    if((type==11||type==12||type==13)&&v>0){
                        *c=*passing;
                        s.idol_status_type=GK_STANCE_NONE;s.idol_status_step_count=v;
                        test(key+" other stance",neg);
                    }
                    if(type==12){
                        *c=*passing;
                        s.idol_status_type=GK_STANCE_LEISURELY;s.idol_status_step_count=std::max<int64_t>(v,1);
                        test(key+" leisurely",!neg);
                    }
                }
                *c=*passing;
                if(t->lesson_type>=0){
                    if(t->lesson_type==3)c->lesson_step_type=1;
                    else s.current_parameter_type=s.current_parameter_type%3+1;
                    test("other lesson",false);
                    if(t->lesson_type==3){
                        for(int step:{2,5,8,30,32,34,1,4,7,20,22,24,29,31,33,36,38,40,42,44,46}){
                            c->lesson_step_type=step;
                            const bool sp=step==2||step==5||step==8||step==30||step==32||step==34;
                            test("lesson step "+to_string(step),sp);
                        }
                        c->lesson_step_type=3;
                        s.has_oikomi_threshold=1;s.oikomi_threshold=s.score;
                        test("hard lesson clear does not imply SP",false);
                    }else{
                        s.has_oikomi_threshold=1;s.oikomi_threshold=s.score+1;
                        test("before oikomi",false);
                        ++s.score;test("at oikomi",true);
                    }
                    *c=*passing;
                }
                if(t->search>=0){
                    run("absent card",ph,nullptr,tc.value,false,true);
                    const auto* q=search_row(c,t->search);
                    if(q->n_card||q->n_cat||q->n_rar||q->n_eg||q->plan>=0||q->tag>=0||q->has_stmin||q->has_stmax){
                        CardView wrong{};
                        if(PredicateCases::prepareCard(c,*q,wrong,false))
                            run("other card",ph,&wrong,tc.value,false,true);
                        else{partial=true;note("no nonmatching card");}
                    }
                    *c=*passing;
                }
                if(ph==13||ph==34){
                    for(int i=0;i<t->n_etype;++i)at("effect "+to_string(i),P64(c,t->etype_off)[i],true);
                    if(t->n_etype)at("other effect",-1,false);
                    if(ph==13&&step>0){
                        c->sc_diff=step-1;test("below increase",false);
                        c->sc_diff=step+1;test("above increase",true);
                    }
                }else if(ph==37||ph==38){
                    if(step){
                        at("earlier stance step",step-1,false);at("later stance step",step+1,false);
                        at("step on entry",step|0x100,true);
                    }else at("same stance",1,false);
                }else if(step>0){
                    const bool timer=ph==21||ph==42;
                    at("before interval",step-1,false);
                    at("after interval",step+1,!timer&&step==1);
                    at("second interval",step*2,!timer);
                    if(ph==22||ph==43)at("installation turn",0,true);
                    if(ph==44){
                        expect("relative count before",trigger_condition_matches(c,t,tc.pc(),step+2,ph,3),0);
                        expect("relative count at",trigger_condition_matches(c,t,tc.pc(),step+3,ph,3),1);
                    }
                    if(ph==52||ph==53){
                        for(bool valid:{false,true}){
                            *c=*passing;
                            auto& te=s.tes[s.n_tes++];te=TES{};
                            te.trigger=t->id;te.remaining_turns=1;te.enchant_id=-1;
                            te.limit_count=te.limit_count_in_turn=-1;
                            te.interval52_count=te.interval53_count=step-1;
                            rebuild_tes_index(c);
                            count_up_interval_body(c,valid?tc.effectType:10,1000);
                            expect(valid?"matching increase":"other increase",te.spent_total,valid);
                        }
                    }
                }
            }
        }catch(const std::exception& e){
            unsupported=true;note(e.what());
            tests.push_back({{"case","trigger fixture"},{"table","triggers"},{"id",id},
                             {"error",e.what()},{"ok",false}});
        }
        const char* status=failed?"failed":unsupported?"unsupported":!positive?"unmatched":
                           !negative||partial?"executed":"verified";
        records.push_back({{"id",id},{"status",status},{"positive",positive},{"negative",negative},
                           {"boundary",boundary},{"detail",detail}});
    }
    return {{"scenarios",scenarios},{"assertions",tests.size()-start},{"records",std::move(records)}};
}
} // namespace ExamMobile
