#pragma once

namespace ExamMobile {
// The client advances TurnCount on the turn boundary. PhaseCounts only
// records eligible events and can diverge when a field condition fails.
inline Json CheckTimers(const Json& data,Json& tests){
    const auto before=tests.size();
    int scenarios=0;
    const string timer21="enchant-p_ef-lesson_sp-lesson_buff-enc01";
    const string interval22="enchant-p_item_effect_01-3-340-0-enc01";
    const string interval35="enchant-p_exam_gimmick-tour-shibuya-stage3_1-enc01";
    const string interval43="enchant-p_item_effect_02-3-302-0-enc01";
    const string delay21="e_effect-exam_effect_timer-0001-01-e_effect-exam_lesson_buff-0004";
    const string delay42="e_effect-exam_effect_timer_end_turn-0001-01-e_effect-exam_lesson-0002-02";
    const string hit42="e_effect-exam_lesson-0002-02";
    auto status=[](const string& key,int age){
        return Json{{"class","TriggerEffectStatusEffect"},{"statusEnchantId",key},{"turnCount",age}};
    };
    auto queued=[](int phase,int span,int age,const string& effect){
        return Json{{"class","TriggerEffectStatusEffect"},{"triggerPhaseTypes",{phase}},
                    {"triggerPhaseValues",{span}},{"turnCount",age},{"effectIdList",{effect}},
                    {"isCountLimited",true},{"count",1}};
    };
    enum class Deck { Standard, Stance, Trouble, Review };
    auto scenario=[&](const string& label,int turn,Json statuses,auto run,Deck deck=Deck::Standard){
        ++scenarios;
        auto expect=[&](const string& name,int64_t actual,int64_t expected){
            tests.push_back({{"case","Timers "+label+" "+name},{"actual",actual},
                             {"expected",expected},{"ok",actual==expected}});
        };
        try{
            auto row=deck==Deck::Review?data.at("tops").at(1):data.at("rows").at(0);
            row["turn"]=turn;
            row["limitTurn"]=8;
            row["turnTargetStatusParameterTypeList"]=std::vector<int>(8,1);
            row["statusList"]=std::move(statuses);
            row["block"]=10;
            if(deck==Deck::Review){
                row["planType"]=2;
                row["block"]=0;
                row["vocalBonusPermil"]=1000;
                row["itemList"]=Json::array({Json{{"id","pitem_02-3-156-1"},{"fireCount",0},{"fireLimit",0}}});
                row["currentTurnStartStatusList"]=Json::array({"Review:"+to_string(15-turn)});
                // Playing the first card drawn on T2 grants another play without changing Review.
                row["cards"]["5"]={{"id","p_card-00-men-3_003"},{"up",0}};
                if(turn==2){
                    // The same decision after reloading the snapshot following the T1 skip.
                    row["judgeParameter"]=14;
                    row["reviewConsumptionSumCount"]=1;
                    row["grave"]=row.at("hand");
                    row["hand"]={5,6,7};
                    row["deck"]={8,9,10};
                    row["currentTurnHandCardList"]=Json::array();
                    for(int n:{5,6,7}){
                        const auto& card=row.at("cards").at(to_string(n));
                        row["currentTurnHandCardList"].push_back({{"id",card.at("id")},{"upgradeCount",card.at("up")}});
                    }
                }
            }
            if(deck==Deck::Trouble)row["cards"]["4"]={{"id","p_card-00-acc-0_002"},{"up",0}};
            if(deck==Deck::Stance){
                const string card="p_card-03-act-100_013";
                row["planType"]=3;
                row["cards"]["1"]={{"id",card},{"up",0},{"cardStatus",{
                    {"id","card_enchant-e_trigger-exam_stance_change_count_interval-2-12-g_effect-lesson_add-20-g_effect-lesson_count_add-1-g_effect-cost_add-1"},
                    {"spendCount",0},{"phaseCounts",{{"35",0}}}}}};
                row["currentTurnHandCardList"][0]={{"id",card},{"upgradeCount",0}};
            }
            Position p(row);
            auto c=p.core.get();
            auto log=std::make_unique<BindLog>();
            std::array<BindTrace,128> trace{};
            log->trace=trace.data();
            log->trace_cap=int(trace.size());
            c->blog=log.get();
            auto first=[&](const string& id){
                const int key=p.db.id(id);
                if(key<0)throw Error("Missing effect "+id);
                for(int i=0;i<log->trace_n;++i)if(trace[i].effect==key)return i;
                return -1;
            };
            auto apply=[&](const string& id){
                auto e=eff_ptr(c,p.db.id(id));
                if(!e)throw Error("Missing timer "+id);
                apply_effect(c,e,1000);
            };
            run(c,c->g.st,expect,first,apply);
            expect("native errors",c->unsup||log->overflow||log->trace_overflow,0);
        }catch(const std::exception& e){
            tests.push_back({{"case","Timers "+label},{"ok",false},{"error",e.what()}});
        }
    };

    Position base(data.at("rows").at(0));
    scenario("HIF opening memory",1,Json::array(),[&](Core* c,ExamStateP& s,auto expect,auto,auto){
        const auto& db=base.db;
        const int wrapper=db.id("enchant-p_ef-hif_memory-p_card-02-men-2_052-enc02");
        const int target=db.id("enchant-p_ef-hif_memory-p_card-02-men-2_052-enc01");
        const int lesson=db.id(timer21);
        if(wrapper<0||target<0||lesson<0)throw Error("Missing opening enchant");
        const auto origin=c->install_origin;
        s.turn=0;
        s.pending_installs[s.n_pending_installs++]=lesson;
        s.pending_installs[s.n_pending_installs++]=wrapper;
        OpenDesc opening{};
        open_statuses(c,&opening);
        expect("ordinary bonus still deferred",s.n_pending_installs,1);
        expect("ordinary bonus order",s.pending_installs[0],lesson);
        expect("only wrapper installed",s.n_tes,1);
        expect("origin restored",c->install_origin,origin);
        if(s.n_tes!=1)return;
        expect("turn zero timer",s.tes[0].interval22_origin,0);
        expect("not spent before deal",s.tes[0].spent_total,0);
        s.turn=1;s._in_turn_start=1;
        session_after_deal(c,1);
        expect("pending consumed",s.n_pending_installs,0);
        expect("wrapper fired once",s.tes[0].spent_total,1);
        expect("card trigger active",s.n_tes,3);
        if(s.n_tes!=3)return;
        expect("ordinary timer still waiting",s.tes[1].spent_total,0);
        expect("granted status",s.tes[2].enchant_id,target);
        expect("memory source",s.tes[2].origin,c->M->sid_memory);
        expect("card trigger unused",s.tes[2].spent_total,0);
        int16_t selected[MAX_SEL]{};
        expect("only ordinary timer due next turn",select_triggers(c,21,nullptr,2,selected),1);
        expect("no duplicate memory grant",selected[0],1);
    });

    auto everyThird=status(interval22,2);
    everyThird["phaseCounts"]={{"22",0}};
    scenario("21 and 22",3,Json::array({status(timer21,0),everyThird}),
        [&](Core* c,ExamStateP& s,auto expect,auto,auto){
            expect("restored statuses",s.n_tes,2);
            int16_t selected[MAX_SEL];
            expect("specified turn not reached",select_triggers(c,21,0,3,selected),0);
            expect("global turn three is early",select_triggers(c,22,0,3,selected),0);
            session_end_turn(c,0);
            session_start_turn(c);
            expect("turn",s.turn,4);
            expect("specified turn reached",s.tes[0].spent_total,1);
            expect("third elapsed turn reached",s.tes[1].spent_total,1);
            expect("combined focus",s.lesson_buff,4);
            expect("specified turn does not repeat",select_triggers(c,21,0,5,selected),0);
        });

    scenario("installed at turn start",4,Json::array({status(timer21,3),status(interval22,3)}),
        [&](Core* c,ExamStateP& s,auto expect,auto,auto){
            if(s.n_tes!=2)throw Error("Missing timer definitions");
            s._in_turn_start=1;
            install_trigger(c,s.tes[0].enchant_id,1,-1,NONE,0,1);
            install_trigger(c,s.tes[1].enchant_id,-1,-1,NONE,0,1);
            expect("installed two independent statuses",s.n_tes,4);
            int16_t selected[MAX_SEL]={-1};
            expect("timer waits a full turn",select_triggers(c,21,0,4,selected),0);
            expect("new timer at age one",select_triggers(c,21,0,5,selected),1);
            expect("only new timer eligible",selected[0],2);
            expect("no interval at age two",select_triggers(c,22,0,6,selected),0);
            expect("both intervals at ages six and three",select_triggers(c,22,0,7,selected),2);
        });
    scenario("start selection",3,Json::array({status("enchant-p_ef-lesson_sp-parameter_buff-enc01",0),
                                               status("enchant-p_item_effect_01-3-051-0-enc01",1)}),
        [&](Core* c,ExamStateP& s,auto expect,auto,auto){
            session_end_turn(c,0);
            session_start_turn(c);
            expect("timer granted good condition",s.parameter_buff_remaining>0,1);
            expect("interval was selected before the grant",s.tes[1].spent_total,0);
            expect("no premature focus",s.lesson_buff,0);
        });

    auto direct=status(interval35,1);
    direct["phaseCounts"]={{"35",0}};
    direct["isCountLimited"]=true;
    direct["count"]=1;
    scenario("35 direct changes",3,Json::array({direct}),
        [&](Core* c,ExamStateP& s,auto expect,auto,auto){
            expect("restored status",s.n_tes,1);
            auto& t=s.tes[0];
            auto& card=c->g.cards[zget(c,Z_HAND,0)];
            stance_change(c,GK_STANCE_CONCENTRATION,1);
            expect("first change",t.phase_count,1);
            expect("no double count",t.spent_total,0);
            expect("separate card counter advances twice",card.stance_count_base,2);
            expect("card interval two fires",card.enchant_fired,1);
            stance_change(c,GK_STANCE_CONCENTRATION,1);
            expect("same genre",t.phase_count,1);
            ++c->indirect_depth;
            stance_change(c,GK_STANCE_PRESERVATION,1);
            --c->indirect_depth;
            expect("indirect change",t.phase_count,1);
            expect("passive change does not grow card",card.enchant_fired,1);
            over_preservation(c);
            expect("preservation upgrade",t.phase_count,1);
            expect("direct count after upgrade",s.direct_stance_change_count,1);
            stance_change(c,GK_STANCE_CONCENTRATION,1);
            expect("second direct change",t.phase_count,2);
            expect("one use spent",t.spent_total,1);
            over_preservation(c);
            expect("new preservation genre",s.direct_stance_change_count,3);
            expect("passive change included in total",s.stance_change_count,4);
            expect("exhausted status stops counting",t.phase_count,2);
        },Deck::Stance);
    direct["phaseCounts"]={{"35",1}};
    scenario("35 restored progress",3,Json::array({direct}),
        [&](Core* c,ExamStateP& s,auto expect,auto,auto){
            expect("prior change",s.tes[0].phase_count,1);
            over_preservation(c);
            expect("second change fires",s.tes[0].spent_total,1);
        });

    scenario("42 and 43",4,Json::array({status("enchant-p_card-01-ido-3_202-enc01",4),
                                        status(interval43,3),queued(42,1,1,hit42)}),
        [&](Core* c,ExamStateP& s,auto expect,auto first,auto){
            expect("pending end timer",s.end_turn_timer_queue.n,1);
            state_end_turn(c,0,1000,1);
            const int a=first("e_effect-exam_lesson_buff-0002");
            const int b=first("e_effect-exam_lesson_depend_block-1100-1000-01");
            const int d=first(hit42);
            expect("phase 5 then 43 then 42",a>=0&&a<b&&b<d,1);
            expect("end timer consumed",s.end_turn_timer_queue.n,0);
            expect("interval queued next draw",s.effect_timer_queue.n,1);
            expect("next draw turn",s.effect_timer_queue.turn[0],5);
        });
    scenario("43 too early",3,Json::array({status(interval43,2)}),
        [&](Core* c,ExamStateP& s,auto expect,auto,auto){
            state_end_turn(c,0,1000,1);
            expect("global multiple ignored",s.tes[0].spent_total,0);
            expect("no draw queued",s.effect_timer_queue.n,0);
        });
    // The T2 and T4 end-turn grants each last three full turns. A skip must
    // leave both layers active on T5, just like a play followed by a skip.
    struct SkipCase { const char* label; int turn; bool playFirst; };
    const SkipCase skips[]={{"43 skip",1,false},{"43 restored skip",2,false},{"43 play then skip",1,true}};
    for(const auto& path:skips){
        const int turn=path.turn;
        auto item=status("enchant-p_item_effect_02-3-156-1-enc01",turn);
        item["triggerItemId"]="pitem_02-3-156-1";
        item["isPassingTurnStart"]=true;
        Json buff={{"class","ReviewStatusEffect"},{"value",15-turn},{"isPassingTurnStart",true}};
        scenario(path.label,turn,Json::array({item,buff}),
            [&](Core* c,ExamStateP& s,auto expect,auto,auto){
                auto skip=[&]{
                    const auto prior=s.turn;
                    if(session_step(c,2,0)||s.turn!=prior+1)throw Error("skip failed on T"+to_string(prior));
                };
                if(turn==1)skip();
                expect("T2 score",s.score,14);
                expect("T2 review",s.review,13);
                expect("T2 after start phase",s._in_turn_start,0);
                if(path.playFirst){
                    expect("extra play card",session_step(c,0,0),0);
                    expect("remains on T2",s.turn,2);
                    expect("one action left",s.playable,1);
                }
                skip();
                expect("T2 grant",s.review_multiple_layers.n,1);
                expect("T2 expiry",s.review_multiple_layers.v[0][1].i,5);
                skip();
                skip();
                expect("T5 review",s.review,10);
                expect("T5 layers",s.review_multiple_layers.n,2);
                expect("T4 expiry",s.review_multiple_layers.v[1][1].i,7);
                const auto score=s.score;
                skip();
                expect("T5 score gain",s.score-score,24);
                expect("T6 surviving layer",s.review_multiple_layers.n,1);
            },Deck::Review);
    }
    scenario("103 and 190",2,Json::array(),
        [&](Core* c,ExamStateP& s,auto expect,auto first,auto apply){
            apply(delay21);
            apply(delay42);
            expect("start timer due",s.effect_timer_queue.turn[0],3);
            expect("end timer due",s.end_turn_timer_queue.turn[0],3);
            session_end_turn(c,0);
            expect("end timer not early",first(hit42),-1);
            session_start_turn(c);
            expect("start timer executed",s.lesson_buff,4);
            expect("start timer removed",s.effect_timer_queue.n,0);
            expect("end timer still pending",first(hit42),-1);
            session_end_turn(c,0);
            expect("end timer executed",first(hit42)>=0,1);
            expect("end timer removed",s.end_turn_timer_queue.n,0);
        });
    scenario("42 zero delay",2,Json::array(),
        [&](Core* c,ExamStateP& s,auto expect,auto first,auto apply){
            s.enthusiastic_buff=5;
            apply("e_effect-exam_effect_timer_end_turn-01-e_effect-exam_enthusiastic_turn_add-0001");
            expect("due this turn",s.end_turn_timer_queue.turn[0],2);
            expect("not applied at installation",first("e_effect-exam_enthusiastic_turn_add-0001"),-1);
            session_end_turn(c,0);
            expect("applied at turn end",first("e_effect-exam_enthusiastic_turn_add-0001")>=0,1);
            expect("enthusiasm retained",s.enthusiastic_buff,5);
            session_start_turn(c);
            session_end_turn(c,0);
            expect("one extension only",s.enthusiastic_buff,0);
        });
    for(int turn:{1,2}){
        scenario("43 age zero turn "+to_string(turn),turn,Json::array({status(interval43,0)}),
            [&](Core* c,ExamStateP& s,auto expect,auto,auto){
                state_end_turn(c,0,1000,1);
                expect("global first turn guard",s.tes[0].spent_total,turn==1?0:1);
            });
    }
    auto review=status("enchant-p_item_effect_02-3-336-1-enc01",2);
    auto aggressive=status("enchant-p_item_effect_02-3-314-1-enc01",2);
    review["phaseCounts"]={{"52",3}};
    aggressive["phaseCounts"]={{"53",4}};
    scenario("52 and 53",3,Json::array({review,aggressive}),
        [&](Core* c,ExamStateP& s,auto expect,auto,auto apply){
            expect("restored statuses",s.n_tes,2);
            ++c->indirect_depth;
            apply("e_effect-exam_review-0001");
            apply("e_effect-exam_card_play_aggressive-0002");
            --c->indirect_depth;
            expect("passive review ignored",s.tes[0].interval52_count,3);
            expect("passive aggressive ignored",s.tes[1].interval53_count,4);
            apply("e_effect-exam_review-0001");
            expect("fourth review gain",s.tes[0].spent_total,1);
            expect("unrelated gain ignored",s.tes[1].spent_total,0);
            apply("e_effect-exam_card_play_aggressive-0002");
            expect("one gain despite magnitude two",s.tes[1].interval53_count,5);
            expect("fifth aggressive gain",s.tes[1].spent_total,1);
        });
    for(bool available:{false,true}){
        Json statuses=Json::array({status("enchant-p_card-00-sup-3_152-enc01",2),
                                   status("enchant-p_item_effect_00-0-004-0-008-enc01",2),
                                   status("enchant-p_card-01-ido-3_233-enc01",2)});
        statuses[0]["phaseCounts"]={{"23",4}};
        statuses[1]["phaseCounts"]={{"25",1}};
        statuses[2]["phaseCounts"]={{"44",1}};
        for(auto& x:statuses){
            x["isCountInTurnLimited"]=true;
            x["limitCountInTurn"]=1;
            x["limitCountInTurnRemain"]=available?1:0;
        }
        scenario(available?"play intervals ready":"play intervals capped",3,std::move(statuses),
            [&](Core* c,ExamStateP& s,auto expect,auto,auto){
                expect("restored statuses",s.n_tes,3);
                CardView v{};
                v.slot=zget(c,Z_HAND,0);
                resolved_copy(&v.r,&c->res[v.slot]);
                int16_t s2[MAX_SEL],s23[MAX_SEL],s25[MAX_SEL];
                int n2=0,n23=0,n25=0;
                card_play_select(c,&v,s2,&n2,s23,&n23,s25,&n25);
                AfterPlay after{};
                after_play_select(c,&v,&after);
                expect("phase 23",n23,available);
                expect("phase 25",n25,available);
                expect("phase 44",after.n44,available);
                expect("phase 23 counter",s.tes[0].phase_count,4+available);
                expect("phase 25 counter",s.tes[1].phase_count,1+available);
                expect("phase 44 counter",s.tes[2].interval44_count,1+available);
            });
    }
    scenario("59 card search",3,Json::array({status("enchant-p_item_effect_01-1-098-refine-enc01",2)}),
        [&](Core* c,ExamStateP& s,auto expect,auto,auto){
            auto draw=[&](int slot){
                CardView v{};
                v.slot=slot;
                resolved_copy(&v.r,&c->res[slot]);
                int16_t selected[MAX_SEL];
                return select_triggers(c,59,&v,1,selected);
            };
            expect("normal card",draw(zget(c,Z_HAND,0)),0);
            expect("unmatched counter",s.tes[0].phase_count,0);
            expect("trouble card",draw(zget(c,Z_DECK,0)),1);
            expect("matching counter",s.tes[0].phase_count,1);
        },Deck::Trouble);
    scenario("expired timers",3,Json::array({queued(21,1,1,"e_effect-exam_lesson_buff-0004"),
                                              queued(42,1,2,hit42)}),
        [&](Core*,ExamStateP& s,auto expect,auto,auto){
            expect("played turn start already passed",s.effect_timer_queue.n,0);
            expect("previous turn end already passed",s.end_turn_timer_queue.n,0);
        });
    // Test timing independent of card availability. The scenarios above
    // additionally exercise dispatch, simultaneous effects and expiration.
    const auto& cfg=data.at("config");
    auto tmp=std::make_unique<Core>();
    auto testRow=[&](const char* table,const string& id,const char* what,int64_t actual,int64_t expected){
        tests.push_back({{"case","Timers "+id+" "+what},{"table",table},{"id",id},
                         {"actual",actual},{"expected",expected},{"ok",actual==expected}});
    };
    for(const auto& rec:cfg.at("clockEffects")){
        const auto id=str(rec,"id"),kind=str(rec,"kind");
        *tmp=*base.core;
        Core* c=tmp.get();
        auto e=eff_ptr(c,base.db.id(id));
        if(!e){testRow("effects",id,"present",0,1);continue;}
        if(kind=="ExamForcePlayCardSearch"||kind=="ExamForcePlayCardSearchWithCost"){
            testRow("effects",id,"payment",e->type,kind=="ExamForcePlayCardSearchWithCost"?187:24);
            testRow("effects",id,"selector",e->search,base.db.id(str(rec,"search")));
            continue;
        }
        auto& st=c->g.st;
        st._in_turn_start=0;
        apply_effect(c,e,1000);
        testRow("effects",id,"dispatch",c->unsup,0);
        if(kind=="ExamCardSearchEffectPlayCountBuff"){
            testRow("effects",id,"installed",st.n_effect_play_count_buffs,1);
            if(!st.n_effect_play_count_buffs)continue;
            auto& repeat=st.effect_play_count_buffs[0];
            testRow("effects",id,"repeat",repeat.repeat_count,num(rec,"value"));
            testRow("effects",id,"uses",repeat.remaining_uses,num(rec,"uses"));
            testRow("effects",id,"selector",repeat.search_id,base.db.id(str(rec,"search")));
            const auto duration=num(rec,"duration");
            testRow("effects",id,"expiry",repeat.until_turn,duration<0?-1:st.turn+duration);
            continue;
        }
        auto& q=kind=="ExamEffectTimerEndTurn"?st.end_turn_timer_queue:st.effect_timer_queue;
        const auto& chain=rec.at("chain");
        testRow("effects",id,"queued",q.n,chain.empty()?0:1);
        if(q.n!=1)continue;
        testRow("effects",id,"due",q.turn[0],st.turn+num(rec,"value"));
        testRow("effects",id,"child count",q.nids[0],chain.size());
        for(int j=0;j<q.nids[0]&&j<int(chain.size());++j)
            testRow("effects",id,"child order",q.ids[0][j],base.db.id(chain[j].get<string>()));
    }
    for(const auto& rec:cfg.at("clockTriggers")){
        auto id=str(rec,"id");
        const int phase=int(num(rec,"phase"));
        auto* c=base.core.get();
        auto tr=trig_row(c,base.db.id(id));
        if(!tr||phase<0||tr->n_phase!=1||tr->n_pval!=1||rec.at("values").size()!=1){
            testRow("triggers",id,"unsupported timing parameters",0,1);
            continue;
        }
        const int64_t span=rec.at("values").at(0).get<int64_t>();
        testRow("triggers",id,"phase",P64(c,tr->phase_off)[0],phase);
        testRow("triggers",id,"span",P64(c,tr->pval_off)[0],span);
        // Isolate the time predicate, without pretending that the play,
        // status prerequisites or card filter were satisfied in this row.
        TriggerRow clock=*tr;
        clock.n_fst=0;clock.search=clock.lesson_type=-1;
        auto match=[&](int64_t tick){return trigger_condition_matches(c,&clock,nullptr,tick,phase,0);};
        testRow("triggers",id,"due",match(span),1);
        if(span>1)testRow("triggers",id,"before",match(span-1),0);
        testRow("triggers",id,"second period",match(span*2),phase==21||phase==42?0:1);
    }
    return {{"scenarios",scenarios},{"assertions",tests.size()-before},
            {"clockEffects",cfg.at("clockEffects").size()},{"clockTriggers",cfg.at("clockTriggers").size()}};
}
} // namespace ExamMobile
