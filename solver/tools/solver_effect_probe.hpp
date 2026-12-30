// Offline only. Exercise the same exported native handlers as the three plugins.
#pragma once
namespace ExamMobile {
struct EffectProbe {
    Position p;
    const MasterDesc& m;
    std::unique_ptr<Core> copy=std::make_unique<Core>();
    std::unique_ptr<BindLog> log=std::make_unique<BindLog>();
    Core* c=copy.get();
    const int slot;
    Json report;
    // -1 means this handler has no predicate of its own.
    int matched=-1;
    std::array<BindTrace,256> trace{};
    explicit EffectProbe(const Json& row):p(row),m(*p.core->M),slot(zget(p.core.get(),Z_HAND,0)) {
        if(zlen(p.core.get(),Z_HAND)<2||zlen(p.core.get(),Z_DECK)<4)
            throw Error("Incomplete probe deck");
    }

    void reset(){
        *c=*p.core;
        c->blog=log.get();
        log->n_events=log->n_selects=log->overflow=0;
        log->trace=nullptr;
        log->trace_n=log->trace_overflow=log->trace_mode=0;
        c->g.st.playing_card=slot;
    }
    void replaceCard(int at,const CardRow& base){
        auto& v=c->g.cards[at];
        auto number=v.number;
        v={};
        v.guid=v.number=number;
        v.produce_card_id=base.id;
        v.current_upgrade_count=v.base_upgrade_count=base.upg;
        v.play_move_position_type=base.move_pos;
        v.has_customizes=v.has_origin_type=v.has_is_initial=1;
        v.grave_source=v.play_trigger_id=v.type9_moved=v.card_status_enchant=v.force_pays_cost=-1;
        c->resolved_valid.word[at>>6]&=~(uint64_t(1)<<(at&63));
        refresh_card(c,at);
    }
    template<class Key,class Run>
    void check(const char* group,int n,Key key,Run run){
        Json ids=Json::array(),errors=Json::array(),blocked=Json::array();
        Json hits=Json::array(),misses=Json::array();
        for(int i=0;i<n;++i){
            reset();
            matched=-1;
            ids.push_back(key(i));
            bool ran=run(i);
            if(c->unsup||log->overflow||log->trace_overflow)
                errors.push_back({i,c->unsup,c->unsup_info,log->overflow||log->trace_overflow});
            else if(!ran)blocked.push_back(i);
            else if(matched>=0)(matched?hits:misses).push_back(i);
        }
        report[group]={{"ids",std::move(ids)},{"errors",std::move(errors)},{"blocked",std::move(blocked)},
                       {"hits",std::move(hits)},{"misses",std::move(misses)}};
    }
    Json scan(int scenario){
        check("effects",m.n_effects,[&](int i){return p.db.label(m.effects[i].id);},[&](int i){
            ++c->indirect_depth;
            apply_effect(c,m.effects+i,1000);
            return true;
        });
        check("triggers",m.n_triggers,[&](int i){return p.db.label(m.triggers[i].id);},[&](int i){
            auto tr=m.triggers+i;
            CardView v{};v.slot=slot;resolved_copy(&v.r,&c->res[slot]);
            field_statuses_hold(c,tr); // Keep the independent field handler check.
            matched=0;
            for(int j=0;j<tr->n_phase&&!c->unsup;++j){
                int phase=int(P64(c,tr->phase_off)[j]);
                if(trigger_condition_matches(c,tr,&v,tr->n_pval?P64(c,tr->pval_off)[0]:0,phase,0))matched=1;
            }
            return true;
        });
        check("searches",m.n_searches,[&](int i){return p.db.label(m.searches[i].id);},[&](int i){
            for(int j=0;j<c->g.n_cards;++j)matches_search(c,j,m.searches+i);
            matched=card_search_count(c,m.searches[i].id)>0;
            return true;
        });
        check("grows",m.n_grows,[&](int i){return p.db.label(m.grows[i].id);},[&](int i){
            auto& res=c->res[slot];
            return resolve_grow(c,rrow(c,&res),&res,m.grows[i].id)!=0;
        });
        check("cards",m.n_cards,[&](int i){return p.db.label(m.cards[i].id)+"/"+to_string(m.cards[i].upg);},[&](int i){
            auto& st=c->g.st;
            st.playing_card=-1;
            if(scenario){
                st.stamina=st.max_stamina=400;
                st.block=100;st.full_power_point=30;st.review=30;st.lesson_buff=30;st.aggressive=30;
                st.parameter_buff_remaining=40;st.parameter_buff_until_turn=st.turn+39;
                st.parameter_buff_multiple_per_turn=1;st.parameter_buff_multiple_until_turn=st.turn+39;
                st.enthusiastic_buff=50;
            }
            if(scenario==1){st.idol_status_type=GK_STANCE_CONCENTRATION;st.idol_status_step_count=2;}
            if(scenario==2){st.idol_status_type=GK_STANCE_FULL_POWER;st.idol_status_step_count=1;}
            if(scenario==4){st.idol_status_type=GK_STANCE_PRESERVATION;st.idol_status_step_count=2;}
            if(scenario==3){st.limit_turn=st.turn;st.extra_turns=0;st.block=0;}
            replaceCard(slot,m.cards[i]);
            if(c->unsup||!can_play(c,slot))return false;
            return session_step(c,0,0)==0;
        });
        std::vector<GimmickRow> gems;
        std::vector<string> groups;
        std::vector<int> priorities;
        for(auto it=p.db.stages.begin();it!=p.db.stages.end();++it)for(auto& v:it.value()){
            groups.push_back(it.key());
            priorities.push_back(v[1].get<int>());
            gems.push_back({v[0].get<int>(),v[1].get<int>(),v[2].get<int>(),v[3].get<int>(),v[4].get<int64_t>(),
                            v[5].get<int>(),v[6].get<int>(),v[7].get<int>(),v[8].get<int>()});
        }
        int first=0,last=0;
        auto round=p.rd;
        check("gimmicks",int(gems.size()),[&](int i){return groups[i];},[&](int i){
            if(i==last){
                first=i;
                while(last<int(groups.size())&&groups[last]==groups[i])++last;
                round.gimmick_rows=gems.data()+first;
                round.n_gimmick_rows=last-first;
            }
            auto& g=gems[i];
            // The native dispatcher takes only the first eligible row per group and draw phase.
            // Compare row indices too, since different priorities can use the same effect.
            int eligible=gimmick_field_matches(c,&g);
            matched=eligible==1&&g.start_turn==c->g.st.turn&&(g.pre_draw==0||g.pre_draw==1);
            for(int j=first;j<i&&matched&&!c->unsup;++j){
                auto& prev=gems[j];
                if(prev.start_turn==g.start_turn&&prev.pre_draw==g.pre_draw&&gimmick_field_matches(c,&prev)==1)
                    matched=0;
            }
            if(c->unsup)return false;
            auto e=eff_ptr(c,g.effect);
            if(!e)return false;
            if(matched){
                c->R=&round;
                log->trace=trace.data();log->trace_cap=int(trace.size());
                apply_gimmick_rows(c,c->g.st.turn,g.pre_draw,g.pre_draw?NONE:1000);
                if(!log->trace_n||trace[0].effect!=g.effect)return false;
            }else{
                // Retain smoke coverage even for turns that none of the snapshots reaches.
                c->indirect_depth++;apply_effect(c,e,1000);
            }
            return true;
        });
        report["gimmicks"]["priorities"]=std::move(priorities);
        check("drinks",m.n_drinks,[&](int i){return p.db.label(m.drinks[i].id);},[&](int i){
            c->g.st.playing_card=-1;c->g.n_drinks=1;c->g.drinks[0]=m.drinks[i].id;
            return session_step(c,1,0)==0;
        });
        check("custs",m.n_custs,[&](int i){return p.db.label(m.custs[i].id)+"/"+to_string(m.custs[i].count);},[&](int i){
            auto& u=m.custs[i];auto& res=c->res[slot];
            for(int j=0;j<u.n_grow;++j)if(!resolve_grow(c,rrow(c,&res),&res,P32(c,u.grow_off)[j]))return false;
            return true;
        });
        check("card_enchants",m.n_card_enchants,[&](int i){return p.db.label(m.card_enchants[i].id);},[&](int i){
            c->g.cards[slot].enchant_fired=0;
            card_enchant_fire(c,slot,m.card_enchants+i,0);
            refresh_card(c,slot);
            return true;
        });
        check("enchants",m.n_enchants,[&](int i){return p.db.label(m.enchants[i].id);},[&](int i){
            int16_t ti=int16_t(c->g.st.n_tes);
            const auto& te=m.enchants[i];
            install_trigger(c,te.id,1,-1,NONE,0,0);
            if(c->unsup||ti>=c->g.st.n_tes)return false;
            auto tr=trig_row(c,te.trigger);
            if(!tr||!tr->n_phase)return false;
            CardView pc{};pc.slot=slot;resolved_copy(&pc.r,&c->res[slot]);
            matched=0;
            for(int j=0;j<tr->n_phase;++j){
                int phase=int(P64(c,tr->phase_off)[j]);
                int16_t selected[MAX_SEL];
                int n=select_triggers(c,phase,&pc,0,selected);
                if(c->unsup)return false;
                if(std::find(selected,selected+n,ti)==selected+n)continue;
                auto before=c->g.st.tes[ti].spent_total;
                run_triggers_body(c,selected,n,phase,&pc,0,1000);
                matched=c->g.st.tes[ti].spent_total>before;
                return matched!=0;
            }
            // Isolated payload check, never credited as a natural trigger.
            run_triggers_body(c,&ti,1,int(P64(c,tr->phase_off)[0]),&pc,0,1000);
            return true;
        });
        return std::move(report);
    }

    Json tests=Json::array();
    void expect(const string& name,int64_t actual,int64_t expected){
        Json t={{"case",name},{"actual",actual},{"expected",expected},
                {"ok",actual==expected&&!c->unsup&&!log->overflow}};
        if(c->unsup)t["native"]={c->unsup,c->unsup_info};
        tests.push_back(std::move(t));
    }
    const CardRow& card(const string& key,int up){
        for(int i=0;i<m.n_cards;++i)if(p.db.label(m.cards[i].id)==key&&m.cards[i].upg==up)return m.cards[i];
        throw Error("Missing card "+key+"/"+to_string(up));
    }
    void cardTests(){
        const string shine="p_card-01-ido-3_340",dream="p_card-01-ido-3_207";
        const int per[]={4,8,10,12};
        for(int up=0;up<4;++up)for(int lost:{0,1,3}){
            auto prepare=[&](const string& key,int turns){
                reset();
                auto& st=c->g.st;
                st.playing_card=-1;
                st.lesson_buff=1;
                grant_parameter_buff_turns(c,turns);
                replaceCard(slot,card(key,up));
                // One unrelated lost card and a matching card outside lost must not count.
                replaceCard(zget(c,Z_HAND,1),card(shine,0));
                for(int j=0;j<lost;++j){
                    int at=zpop(c,Z_DECK,zlen(c,Z_DECK)-1);
                    replaceCard(at,card(shine,j));
                    c->g.zone[Z_LOST][c->g.zone_n[Z_LOST]++]=at;
                }
            };
            string suffix="/"+to_string(up)+" lost="+to_string(lost);
            for(int turns:{9,10}){
                prepare(shine,turns);
                auto& st=c->g.st;
                int64_t expected=0;
                if(turns==10){
                    st.lesson_buff=0; // Focus is spent before the hit.
                    auto amount=calculate_adding_parameter(c,1+lost*per[up],0,0.);
                    add_parameter(c,amount,parameter_permil(c));
                    expected=st.score;
                    prepare(shine,turns);
                }
                string label=shine+suffix+" buff="+to_string(turns);
                expect(label+" playable",can_play(c,slot),1);
                if(can_play(c,slot)){
                    expect(label+" play",session_step(c,0,0),0);
                    expect(label+" score",st.score,expected);
                    expect(label+" focus",st.lesson_buff,0);
                    expect(label+" hand",zlen(c,Z_HAND),3);
                }
            }
            for(int turns:{19,20}){
                prepare(dream,turns);
                string label=dream+suffix+" buff="+to_string(turns);
                expect(label+" playable",can_play(c,slot),turns==20);
                if(turns==20&&can_play(c,slot)){
                    c->g.st.playable_add_stock=1;
                    c->g.st.parameter_buff_passing_turn_start=1;
                    sync_playable(&c->g.st);
                    expect(label+" play",session_step(c,0,0),0);
                    if(c->unsup)continue;
                    expect(label+" turns",c->g.st.parameter_buff_remaining,20+lost);
                    expect(label+" expiry",c->g.st.parameter_buff_until_turn,20+lost);
                    expect(label+" next turn",session_step(c,2,0),0);
                    expect(label+" encore",c->g.st.parameter_buff_remaining,19+2*lost);
                }
            }
        }
    }
    void growthTests(){
        for(string name:{"lesson","lesson_count","block","full_power_point"}){
            reset();
            auto& res=c->res[slot];
            auto grow=[&](string id){
                int key=p.db.id("g_effect-"+name+"_"+id);
                if(key<0||!resolve_grow(c,rrow(c,&res),&res,key))throw Error("Missing growth "+name+" "+id);
            };
            int type=name=="block"?3:name=="full_power_point"?49:1;
            auto read=[&](){
                if(name=="lesson_count")return res.lesson_count_add;
                if(name=="lesson")return res.lesson_add;
                return res_get(res.n_va,res.va_t,res.va_v,type);
            };
            grow("reduce-2");grow("add-1");grow("reduce-1");
            expect(name+" signed stacking",read(),-2);
            Eff eff{};eff.type=type;eff.has_v1=eff.has_count=1;eff.v1=eff.count=1;
            auto gain=[&](){
                auto& st=c->g.st;
                return type==3?st.block:type==49?st.full_power_point:st.score;
            };
            c->g.st.block=c->g.st.full_power_point=5;
            auto before=gain();
            apply_card_effect(c,&res,&eff,1000);
            expect(name+" floor",gain()-before,0);
            grow("add-1");grow("add-1");
            expect(name+" restored",read(),0);
            apply_card_effect(c,&res,&eff,1000);
            expect(name+" recovery",gain()-before,1);
        }
    }
    void triggerTests(){
        auto install=[&](const string& id){
            int sid=p.db.id(id);
            if(sid<0)throw Error("Missing enchant "+id);
            install_trigger(c,sid,-1,-1,NONE,0,0);
        };
        for(int variant:{0,1}){
            reset();auto& st=c->g.st;
            st.playing_card=-1;
            string id="enchant-p_item_effect_01-3-393-"+to_string(variant)+"-enc01";
            install(id);
            dispatch(c,28,0,0,1000);
            expect(id+" preparation",st.meta_stage,1);
            expect(id+" focus",st.lesson_buff,2);
            expect(id+" buff",st.parameter_buff_remaining,variant?2:0);
            expect(id+" midpoint",st.meta_before_turns,2);
            expect(id+" focus bonus",meta_buff_value(c,3),4);
            expect(id+" no fusion",p.rd.synchro,0);
            state_start_turn_pre(c,2,1,1000);
            expect(id+" last preparation turn",st.meta_stage,1);
            state_start_turn_pre(c,3,1,1000);
            expect(id+" transformed",st.meta_stage,2);
            expect(id+" focus penalty",meta_buff_value(c,3),2);
            auto e=eff_ptr(c,p.db.id("e_effect-exam_metamorphose"));
            if(!e)throw Error("Missing metamorphose effect");
            apply_effect(c,e,1000);
            expect(id+" duplicate",st.meta_stage,2);
        }
        reset();
        c->g.st.playing_card=-1;
        install("enchant-pitem_03-3-088-challenge-enc01");
        for(int turn:{1,2}){
            if(turn==2)state_start_turn_pre(c,turn,1,1000);
            int hand=zlen(c,Z_HAND);
            dispatch(c,27,0,0,1000);
            expect("dumbbell draw "+to_string(turn),zlen(c,Z_HAND),hand+1);
            expect("dumbbell strength "+to_string(turn),c->res[slot].lesson_add,-2*turn);
        }
        reset();
        for(bool after:{false,true}){
            auto row=p.row;
            row["statusList"]=Json::array({Json{{"class","MetamorphoseStatusEffect"},{"isAfter",after},{"beforeTurnCount",2}}});
            Position loaded(row);
            expect("restore metamorphose "+to_string(after),loaded.core->g.st.meta_stage,after?2:1);
        }
    }
    void boundaryTests(){
        // MasterTrans ProduceExamTrigger/ProduceExamStatusEnchant: visual, aggressive >= 5.
        const string enchant="enchant-p_item_effect_02-3-064-0-enc01";
        const string trigger="e_trigger-exam_card_play-card_play_aggressive_up-5-lesson_visual";
        for(int colour:{1,3})for(int strength:{4,5}){
            reset();
            auto& st=c->g.st;
            st.current_parameter_type=colour;st.aggressive=strength;st.block=0;
            auto tr=trig_row(c,p.db.id(trigger));
            int sid=p.db.id(enchant);
            if(!tr||!tr->n_phase||sid<0)throw Error("Missing visual trigger or enchant");
            install_trigger(c,sid,1,-1,NONE,0,0);
            if(c->unsup)throw Error("Cannot install "+enchant);
            CardView pc{};pc.slot=slot;resolved_copy(&pc.r,&c->res[slot]);
            int phase=int(P64(c,tr->phase_off)[0]);
            bool hit=colour==3&&strength==5;
            string label=trigger+" colour="+to_string(colour)+" strength="+to_string(strength);
            expect(label+" condition",trigger_condition_matches(c,tr,&pc,0,phase,0),hit);
            dispatch(c,phase,&pc,0,1000);
            expect(label+" block",st.block,hit?7:0);
            dispatch(c,phase,&pc,0,1000);
            expect(label+" once",st.block,hit?7:0);
        }
        // ProduceExamGimmickEffectGroup priority 4, turn 8, after draw, aggressive >= 23.
        const string group="p_e_gim-exam_card_play_aggressive-0-produce-002-da-hard-final";
        auto row=p.row;
        row["gimmickGroupId"]=group;
        row["limitTurn"]=8;
        Position stage(row);
        for(int turn:{7,8})for(int strength:{22,23})for(int pre:{0,1}){
            reset();
            c->R=&stage.rd;
            auto& st=c->g.st;
            st.turn=turn;st.limit_turn=8;st.aggressive=strength;st.block=0;
            apply_gimmick_rows(c,turn,pre,pre?NONE:1000);
            expect(group+" turn="+to_string(turn)+" strength="+to_string(strength)+" pre="+to_string(pre),
                   st.block,turn==8&&strength==23&&!pre?33:0);
        }
    }
    void snapshotTests(){
        reset();
        auto row=p.row;
        auto replace=[&](const string& id){
            row["cards"]["1"]={{"id",id},{"up",0}};
            row["currentTurnHandCardList"][0]={{"id",id},{"upgradeCount",0}};
        };
        auto rejected=[](const Json& snapshot){
            try{ Position restored(snapshot);return false; }
            catch(const Error&){return true;}
        };
        replace("p_card-00-act-0_001");
        row["isTurnCardPlayEnd"]=nullptr;
        expect("unknown normal play not granted",rejected(row),1);
        row["isTurnCardPlayEnd"]=false;
        row["statusList"]=Json::array({Json{{"class","SearchPlayCardLimitStatusEffect"},{"searchId","unknown"}}});
        expect("unknown prohibition blocks advice",rejected(row),1);
        row["statusList"]=Json::array({Json{{"class","PanicStatusEffect"},{"turn",2}}});
        row["stamina"]=4;
        expect("panic missing actual costs",rejected(row),1);
        for(auto& n:row.at("hand"))row["cards"][n.dump()]["hasPanicStaminaFix"]=false;
        row["cards"]["1"].update(Json{{"hasPanicStaminaFix",true},{"panicStaminaFix",7},{"panicStaminaUntilTurn",1}});
        Position panic(row);
        auto a=panic.core.get();
        expect("panic cost exceeds stamina",can_play(a,zget(a,Z_HAND,0)),0);
        expect("panic remains next turn",a->g.st.panic_until_turn,2);
        row=p.row;
        row["lastPlayedInstance"]=1;
        row["lastPlayedCategory"]=2;
        row["lastPlayedKnown"]=true;
        Position prev(row);
        expect("last play from play log",prev.core->g.st.last_played_card_category,2);
        row.erase("lastPlayedCategory");
        expect("confirmed empty play log",Position(row).core->g.st.last_played_card_category,NONE);
        row.erase("lastPlayedKnown");
        expect("legacy last instance",Position(row).core->g.st.last_played_card_category,1);
        row=p.row;
        for(const auto& kind:{string("Review"),string("LessonBuff")}){
            row["statusList"]=Json::array({Json{{"class",kind+"MultipleStatusEffect"},{"value",200},{"turn",-1}}});
            Position pos(row);
            auto state=pos.core.get();
            const bool review=kind=="Review";
            auto effect=eff_ptr(state,pos.db.id(review?"e_effect-exam_review_multiple-0100-inf":
                                                       "e_effect-exam_lesson_buff_multiple-0100-inf"));
            if(!effect)throw Error("missing permanent multiplier");
            apply_effect(state,effect,NONE);
            auto& st=state->g.st;
            expect(kind+" combined permanent layer",review?st.review_multiple_layers.n:st.lesson_buff_multiple_layers.n,1);
            expect(kind+" permil before float summation",ceil_f32(f32_mul(review?st.review_multiple:st.lesson_buff_multiple,10.)),13);
        }
        row=p.row;row["planType"]=3;
        replace("p_card-03-act-3_188");
        row["cards"]["1"]["isGenerated"]=true;
        row["cards"]["1"]["cardStatus"]={{"id",p.db.label(card("p_card-03-act-3_188",0).status_enchant)},
                                       {"phaseCounts",{{"35",2}}},{"spendCount",0}};
        row["stanceChangeCount"]=row["directStanceChangeCount"]=5;
        Position generated(row);
        auto g=generated.core.get();
        auto& generatedCard=g->g.cards[zget(g,Z_HAND,0)];
        stance_change(g,GK_STANCE_CONCENTRATION,1);
        expect("generated card ignores previous changes",generatedCard.enchant_fired,0);
        stance_change(g,GK_STANCE_PRESERVATION,1);
        expect("generated card reaches own interval",generatedCard.enchant_fired,1);
        replace("p_card-03-ido-3_247");
        row["cards"]["1"]["cardStatus"]={{"id",p.db.label(card("p_card-03-ido-3_247",0).status_enchant)},
                                       {"phaseCounts",{{"23",1},{"35",0}}},{"spendCount",0}};
        Position halfway(row);
        expect("matching plays since last growth",halfway.core->g.cards[zget(halfway.core.get(),Z_HAND,0)].stance_count_base,1);
    }
    void selectionTests(){
        reset();
        auto row=p.row;
        row["planType"]=3;
        row["cards"]["1"]={{"id","p_card-03-ido-3_107"},{"up",0}};
        row["currentTurnHandCardList"][0]={{"id","p_card-03-ido-3_107"},{"upgradeCount",0}};
        row["drinkList"]=Json::array({Json{{"id","pdrink_03-2-007"}}});
        Position pos(row);
        auto engine=pos.core.get();
        for(int goal:{0,1,2}){
            auto s=std::make_unique<Search>();
            auto rules=std::make_unique<RuleTable>();
            SearchParams params{};params.pick_variants=2;
            // choices() is called directly, before policy_search_native's initialization.
            std::fill_n(s->kid,S_MAXK*2,-1);
            s->P=&params;s->root=engine;
            if(goal){
                auto& rule=rules->r[rules->n++];
                if(goal==2){rule.abs_mask=~uint64_t(0);rule.mode=RT_FORBID;rule.target=RT_T_DRINK;}
                else{rule.mode=RT_MS_GOAL;rule.field=RT_F_SCORE;rule.target=RT_T_NONE;rule.value=500;rule.weight=1;rules->has_milestones=1;}
                s->rules=rules.get();s->rs=rules->root;
            }
            uint16_t actions[S_MAXA]{};
            TraceStep trace{};
            const auto rng=engine->g.rng;
            const int count=choices(s.get(),engine,0,actions,&trace);
            int play=0,drink=0;
            for(int i=0;i<count;++i){
                int code=actions[i]>>8;
                if(code==4&&(actions[i]&128))++play;
                if(code==4&&!(actions[i]&128))++drink;
                if(goal==2&&code==0)throw Error("forbidden drink in legal choices");
            }
            const auto label="direct selection goal "+to_string(goal);
            expect(label+" native action builder",s->failed,0);
            expect(label+" card variants",play>=1,1);
            expect(label+" drink variants",drink>=1,goal!=2);
            expect(label+" probe leaves RNG unchanged",engine->g.rng,rng);
            expect(label+" probe leaves drink unchanged",engine->g.n_drinks,1);
        }
    }
    Json regression(){
        // A missing handler must not hide unrelated failures in the table scan.
        for(auto group:{&EffectProbe::cardTests,&EffectProbe::growthTests,&EffectProbe::triggerTests,&EffectProbe::boundaryTests,
                        &EffectProbe::snapshotTests,&EffectProbe::selectionTests}){
            try{(this->*group)();}
            catch(const std::exception& e){tests.push_back({{"case",e.what()},{"ok",false}});}
        }
        return std::move(tests);
    }
};
} // namespace ExamMobile
