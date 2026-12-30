#pragma once

namespace ExamMobile {
// Execute the compiled payload against a real restored position. MasterTrans
// supplies the expected targets, limits and weighted pool, not the engine.
inline Json CheckGeneration(const Json& data,Json& tests){
    const auto before=tests.size();
    int scenarios=0,generated=0,batches=0,duplicates=0,selections=0,remaps=0,pools=0;
    const auto& records=data.at("config").at("generation");
    for(const auto& spec:records){
        const string id=str(spec,"id"),kind=str(spec,"kind"),zone=str(spec,"zone");
        bool copy=kind=="ExamCardDuplicate",pool=!str(spec,"pool").empty();
        bool force=kind=="ExamForcePlayCardSearch"||kind=="ExamForcePlayCardSearchWithCost";
        bool over=str(spec,"count")=="Over",shortage=str(spec,"count")=="Shortage";
        int minimum=int(num(spec,"minimum")),maximum=int(num(spec,"maximum"));
        if(pool)++pools;
        std::vector<int> samples{0};
        if(copy)samples={-1,0,1,2};
        else if(over)samples={0,1,3};
        else if(shortage)samples={7,maximum-1,maximum,maximum+1};
        else if(zone=="Hand")samples={0,1};
        for(int sample:samples){
            ++scenarios;
            string label="Generation "+id+" sample="+to_string(sample)+" ";
            auto expect=[&](const string& name,int64_t actual,int64_t wanted){
                tests.push_back({{"case",label+name},{"table","effects"},{"id",id},
                                 {"actual",actual},{"expected",wanted},{"ok",actual==wanted}});
            };
            try{
                auto row=data.at("tops").at(0);
                // Use separate live instances of one card, distinguished by
                // upgrade, acquired growth or an actual Refine customization.
                if(copy)for(int j=0;j<3;++j){
                    auto& x=row["cards"][to_string(j+1)];
                    x={{"id","p_card-00-act-2_009"},{"up",int(j!=2)}};
                    if(j==1){
                        x["produceCardCustomizeIdList"]={"p_card_custom-refine_plan1-001"};
                        x["customizeCountList"]={1};
                    }
                    if(j==2)x["affectGrowEffectIdList"]={"g_effect-lesson_add-1"};
                    row["currentTurnHandCardList"][j]={{"id",x["id"]},{"upgradeCount",x["up"]}};
                }
                if(shortage){
                    row["deck"]=Json::array();
                    for(int j=0;j<sample;++j){
                        row["cards"][to_string(4+j)]={{"id","p_card-00-act-0_001"},{"up",0}};
                        row["deck"].push_back(4+j);
                    }
                }
                if(over)for(int j=0;j<sample;++j){
                    int n=row["deck"].back().get<int>();
                    row["deck"].erase(row["deck"].end()-1);
                    row["lost"].push_back(n);
                    row["cards"][to_string(n)]={{"id",spec.at("target")},{"up",0}};
                }
                if(!copy&&zone=="Hand"&&sample==1)for(int i=0;i<2;++i){
                    int n=row["deck"].back().get<int>();
                    row["deck"].erase(row["deck"].end()-1);
                    row["hand"].push_back(n);
                    const auto& x=row["cards"][to_string(n)];
                    row["currentTurnHandCardList"].push_back({{"id",x["id"]},{"upgradeCount",x["up"]}});
                }
                Position p(row);
                auto c=p.core.get();
                const auto* e=eff_ptr(c,p.db.id(id));
                if(!e)throw Error("missing effect");
                auto& g=c->g;
                int start=g.n_cards,deck=zlen(c,Z_DECK),hand=zlen(c,Z_HAND);
                int wanted=maximum;
                if(copy)wanted=sample<0?0:1;
                else if(shortage)wanted=std::max(0,maximum-sample);
                else if(over)wanted=std::max(0,sample-minimum);
                if(shortage||over){
                    expect("reference",e->pick_ref,p.db.id(str(spec,"ref")));
                    expect("reference count",search_count(c,e->pick_ref),sample);
                }
                std::map<std::pair<int,int>,int> available;
                if(pool){
                    const auto* sr=search_row(c,e->search);
                    int pi=sr?BY(c,4,sr->pool):-1;
                    if(pi<0)throw Error("missing pool");
                    const auto& raw=spec.at("ratios");
                    const auto& compiled=c->M->pools[pi];
                    expect("pool",sr->pool,p.db.id(str(spec,"pool")));
                    expect("pool rows",compiled.n_ent,int(raw.size()));
                    bool same=true;
                    for(int k=0;k<int(raw.size());++k){
                        const auto& v=raw.at(k);
                        int card=p.db.id(str(v,"id")),level=int(num(v,"upgradeCount"));
                        const auto* def=card_row(c,card,level);
                        if(!def)throw Error("missing pool card");
                        if(def->plan>1)g.st.plan_type=def->plan;
                        available[{card,level}]+=int(num(v,"ratio"));
                        if(k<compiled.n_ent){
                            const auto* entry=P64(c,compiled.ent_off+3*k);
                            same&=entry[0]==card&&entry[1]==num(v,"ratio")&&entry[2]==level;
                        }
                    }
                    expect("pool ids upgrades and weights",same,1);
                    int total=0;
                    for(auto& [key,weight]:available){
                        int plan=card_row(c,key.first,key.second)->plan;
                        if(plan!=1&&plan!=g.st.plan_type)weight=0;
                        total+=weight;
                    }
                    wanted=std::min(wanted,total);
                }
                auto log=std::make_unique<BindLog>();
                c->blog=log.get();
                if(copy){
                    auto& q=g.st.select_index_queue;
                    q.n=1;q.len[0]=wanted;q.v[0][0]=sample;
                }
                apply_effect(c,e,1000);
                if(c->unsup||log->overflow)throw Error("handler error "+to_string(c->unsup)+"/"+to_string(c->unsup_info));
                int made=g.n_cards-start;
                generated+=made;
                expect("count",made,wanted);
                if(copy){
                    ++selections;
                    expect("selection consumed",g.st.select_index_queue.n,0);
                    expect("selection events",log->n_selects,1);
                    if(log->n_selects){
                        const auto& choice=log->selects[0];
                        expect("selection min",choice.pick_min,minimum);
                        expect("selection max",choice.pick_max,maximum);
                        expect("candidates",choice.n_cand,hand);
                        expect("selection count",choice.n_picked,wanted);
                        if(wanted&&choice.n_picked)expect("chosen instance",choice.picked[0].n,sample+1);
                    }
                }
                bool identities=true,placement=true,attributes=true;
                std::map<std::pair<int,int>,int> seen;
                int handSpace=std::max(0,int(g.d_hand_limit)-hand);
                for(int j=0;j<made;++j){
                    int slot=start+j;
                    const auto& v=g.cards[slot];
                    auto key=std::make_pair(v.produce_card_id,v.current_upgrade_count);
                    ++seen[key];
                    identities&=v.number.g&&v.number.n==j+1&&v.guid.g&&v.guid.n==v.number.n;
                    if(pool)attributes&=(--available[key]>=0);
                    else if(copy&&sample>=0){
                        const auto& src=g.cards[zget(c,Z_HAND,sample)];
                        attributes&=key.first==src.produce_card_id&&key.second==src.current_upgrade_count&&
                            v.n_grows==(sample==2)&&v.n_customizes==(sample==1)&&
                            (!v.n_grows||v.grows[0]==src.grows[0])&&
                            (!v.n_customizes||(v.customize_id[0]==src.customize_id[0]&&v.customize_count[0]==1));
                    }else attributes&=key.first==p.db.id(str(spec,"target"))&&key.second==num(spec,"up");
                    int occurrences=0;
                    for(size_t z=0;z<std::size(g.zone_n);++z)
                        for(int i=0;i<g.zone_n[z];++i)occurrences+=g.zone[z][i]==slot;
                    placement&=occurrences==(force?0:1);
                    if(force)placement&=j<g.st.n_force&&g.st.force[j]==slot;
                    else if(zone=="Grave")placement&=zfind(c,Z_GRAVE,slot)>=0;
                    else if(zone=="DeckFirst")placement&=zfind(c,Z_DECK,slot)==j;
                    else if(zone=="DeckLast")placement&=zfind(c,Z_DECK,slot)==deck+j;
                    else if(zone=="DeckRandom")placement&=zfind(c,Z_DECK,slot)>=0;
                    else if(zone=="Hand")placement&=j<handSpace?zfind(c,Z_HAND,slot)==hand+j:
                                                                   zfind(c,Z_DECK,slot)==j-handSpace;
                    else placement=false;
                }
                expect("new instance numbers",identities,1);
                expect("destination",placement,1);
                expect("card identity upgrade growth and customization",attributes,1);
                if(made>1){
                    ++batches;
                    if(int(seen.size())<made)++duplicates;
                    // Recreate Unity assigning different numbers without dropping
                    // any card attributes, original instances, or zone ordering.
                    Plan plan;
                    for(int i=0;i<start;++i)plan.original.push_back(g.cards[i].number.n);
                    plan.before.emplace_back(*c,false);
                    auto& point=plan.before.back();
                    for(int j=0;j<made;++j)point.picks.push_back({g.cards[start+j].number.n,1});
                    for(int j=0;j<made;++j){
                        auto& v=g.cards[start+j];
                        v.number.g=0;v.number.n=1000+made-j;v.guid=v.number;
                    }
                    g.d_generated_card_count=0;
                    bool aligned=plan.align(0,Checkpoint(*c));
                    expect("restore generated batch",aligned,1);
                    std::map<int,int> allocated;
                    for(int j=0;j<made;++j){
                        const auto& pick=plan.before.front().picks.at(j);
                        int live=1000+made-pick[0];
                        if(pick[1]||live<0||live>=made||++allocated[live]!=1){aligned=false;continue;}
                        // The order within each zone did not change. Reversed
                        // numeric labels must not reverse those occurrences.
                        aligned&=live==j;
                        const auto& v=g.cards[start+live];
                        const auto& expected=g.cards[start+j];
                        aligned&=v.produce_card_id==expected.produce_card_id&&v.current_upgrade_count==expected.current_upgrade_count;
                    }
                    expect("one-to-one rebinding",aligned,1);
                    remaps+=aligned;
                }
            }catch(const std::exception& ex){
                tests.push_back({{"case",label},{"table","effects"},{"id",id},{"ok",false},{"error",ex.what()}});
            }
        }
    }
    return {{"assertions",tests.size()-before},{"effects",records.size()},{"scenarios",scenarios},
            {"generatedCards",generated},{"batches",batches},{"duplicates",duplicates},
            {"selections",selections},{"remaps",remaps},{"pools",pools}};
}
} // namespace ExamMobile
