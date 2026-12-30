#pragma once

namespace ExamMobile {
inline Json CheckPoolFilters(const Json& data,Json& tests){
    const auto start=tests.size();
    int scenarios=0,pools=0,forced=0,empty=0;
    const string flower="p_card-00-sup-3_024";
    Json base={{"mode","Audition"},{"planType",2},{"turn",2},{"limitTurn",4},
        {"turnTargetStatusParameterTypeList",{1,1,1,1}},{"currentParameterType",1},
        {"seed",333},{"random",333},{"vocalBonusPermil",1000},{"danceBonusPermil",1000},
        {"visualBonusPermil",1000},{"judgeParameter",0},{"stamina",30},{"maxStamina",30},
        {"currentTurnTotalConsumeStamina",0},{"examCardPlayCount",0},{"turnCardPlayCount",0},
        {"isTurnCardPlayEnd",false},{"playableValueAddCount",1},{"hand",{1}},{"deck",{2,3,4}}};
    for(auto key:{"hold","grave","lost","remove","itemList","drinkList","statusList",
                  "supportCardList","turnUseSupportCardIdList","currentTurnStartStatusList"})
        base[key]=Json::array();
    base["currentTurnHandCardList"]=Json::array({Json{{"id",flower},{"upgradeCount",0}}});
    base["cards"]["1"]={{"id",flower},{"up",0}};
    for(int k=2;k<=4;++k)base["cards"][to_string(k)]={{"id","p_card-00-act-0_001"},{"up",0}};
    Position master(base);

    // Use the raw ProduceCardPool ratios supplied by solver_bench. Restricting
    // a pool to one ID leaves every weighted copy of that ID in the draw.
    for(const auto& spec:data.at("config").at("generation")){
        const string pool=str(spec,"pool");
        if(pool.empty())continue;
        ++pools;
        const auto& raw=spec.at("ratios");
        const string effect=str(spec,"id");
        const bool force=str(spec,"kind").find("ForcePlay")!=string::npos;
        const bool shortage=str(spec,"count")=="Shortage";
        if(force)++forced;
        auto definition=[&](const Json& entry){
            auto* card=card_row(master.core.get(),master.db.id(str(entry,"id")),int(num(entry,"upgradeCount")));
            if(!card)throw Error("missing pool card "+str(entry,"id"));
            return card;
        };
        using Tickets=std::vector<const Json*>;
        auto run=[&](const string& name,Json row,const Tickets& tickets,bool play=false)->string{
            ++scenarios;
            if(tickets.empty())++empty;
            const string label="pool "+pool+" "+name+" ";
            auto expect=[&](const string& what,const Json& got,const Json& want){
                tests.push_back({{"case",label+what},{"table","effects"},{"id",effect},
                    {"actual",got},{"expected",want},{"ok",got==want}});
            };
            Position position(row);
            auto copy=std::make_unique<Core>();
            auto* c=copy.get();
            core_copy(c,position.core.get());
            const auto* e=eff_ptr(c,position.db.id(effect));
            if(!e)throw Error("missing pool effect "+effect);
            auto& g=c->g;
            const int first=g.n_cards;
            uint32_t rng=g.rng;
            auto next=[&](){
                uint32_t v=rng;
                rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;
                return v;
            };
            const int count=std::min(int(tickets.size()),shortage?int(num(spec,"maximum"))-3:1);
            const Json* winner=nullptr;
            if(count>0){
                // With a single pick the minimum second-pass key wins. The
                // shortage cases contain only copies of the same retained ID.
                for(size_t i=0;i<tickets.size();++i)next();
                uint32_t low=0;
                for(auto card:tickets){
                    auto key=next();
                    if(!winner||key<low){winner=card;low=key;}
                }
                next(); // inclusive pick-count roll
                if(shortage)for(size_t i=0;i<tickets.size();++i)next();
                for(int i=0;i<count;++i)next(); // final key or random insertion
            }
            if(play)expect("manual play",session_step(c,0,0),0);
            else apply_effect(c,e,1000);
            expect("supported",c->unsup,0);
            expect("generated",g.n_cards-first,count);
            expect("forced plays",g.st.n_force,force?count:0);
            expect("remaining RNG",g.rng,rng);
            bool correct=true;
            for(int j=first;j<g.n_cards;++j){
                const auto& card=g.cards[j];
                correct&=winner&&position.db.label(card.produce_card_id)==str(*winner,"id")&&
                    card.current_upgrade_count==num(*winner,"upgradeCount");
                correct&=force?(g.st.n_force==1&&g.st.force[0]==j):zfind(c,shortage?Z_DECK:Z_HAND,j)>=0;
            }
            expect("identity, tier and destination",correct,true);
            if(play){
                std::array<int,3> deck{2,3,4};
                for(int n=3;n>1;--n)std::swap(deck[n-1],deck[(uint64_t(next())*n)>>32]);
                deck_shuffle(c);
                std::vector<int> observed;
                for(int j=0;j<zlen(c,Z_DECK);++j)observed.push_back(g.cards[zget(c,Z_DECK,j)].number.n);
                expect("next shuffle",observed,deck);
                expect("post-shuffle RNG",g.rng,rng);
            }
            return winner?str(*winner,"id"):string();
        };
        const auto chosen=std::find_if(raw.begin(),raw.end(),[&](const Json& v){
            return num(v,"ratio")>0&&definition(v)->plan>1;
        });
        if(chosen==raw.end())throw Error("no plan-specific test candidate in "+pool);
        const string keep=str(*chosen,"id");
        Json row=base;
        row["planType"]=definition(*chosen)->plan==2?3:2;
        auto& blocked=row["produceCardBlackList"]=Json::array();
        Tickets single;
        for(const auto& v:raw){
            if(str(v,"id")==keep)single.insert(single.end(),size_t(num(v,"ratio")),&v);
            else blocked.push_back(v.at("id"));
        }
        run("other plan without permission",row,{});
        row["planIgnoreProduceCardWhiteList"]={keep,keep};
        run("cross-plan weighted draw",row,single);
        blocked.push_back(keep);
        run("exclusion overrides permission",row,{});
        if(pool!="p_random_pool-all-upgrade_1")continue;

        Tickets eligible;
        for(const auto& v:raw){
            const auto plan=definition(v)->plan;
            if(plan==1||plan==2)eligible.insert(eligible.end(),size_t(num(v,"ratio")),&v);
        }
        for(int seed:{333,1,42,2026,123456789}){
            row=base;
            row["random"]=seed;
            row["planIgnoreProduceCardWhiteList"]=nullptr;
            const string selected=run("manual "+to_string(seed),row,eligible,true);
            row["produceCardBlackList"]={selected,selected};
            Tickets filtered;
            for(auto v:eligible)if(str(*v,"id")!=selected)filtered.push_back(v);
            run("manual blacklist "+to_string(seed),row,filtered,true);
        }
    }
    if(!pools||!forced)throw Error("missing generation or force-play pool fixtures");
    // Reduced Tower transitions. Compare the persistent layers, not only the
    // score: an inapplicable grow can otherwise survive until a later replay.
    for(bool mixed:{true,false}){
        ++scenarios;
        const string label=mixed?"mixed growth ":"start-turn growth ";
        auto expect=[&](const string& what,const Json& got,const Json& want){
            tests.push_back({{"case",label+what},{"actual",got},{"expected",want},{"ok",got==want}});
        };
        Json row=base;
        row.update({{"mode","Tower"},{"planType",4},{"playableValueAddCount",0},
            {"turn",mixed?1:3},{"cards",Json::object()},{"currentTurnHandCardList",Json::array()}});
        auto card=[&](int n,const string& id,int up){
            row["cards"][to_string(n)]={{"id",id},{"up",up}};
        };
        if(mixed){
            row["hand"]={3,16,1};row["deck"]={11,15,8,19,5};
            card(3,"p_card-03-men-2_066",1);card(16,"p_card-03-men-2_066",0);
            card(1,"p_card-03-ido-3_166",1);card(11,"p_card-00-sup-3_152",1);
            card(15,"p_card-03-men-1_039",0);card(8,"p_card-03-men-2_080",1);
            card(19,"p_card-03-act-0_047",0);card(5,"p_card-03-act-3_189",1);
            row["cards"]["5"]["produceCardCustomizeIdList"]={"p_card_custom-wrapper-p_card-03-act-3_189-a-01"};
            row["cards"]["5"]["customizeCountList"]={1};
            row["statusList"].push_back({{"class","PlayCountBuffStatusEffect"},{"count",1},
                {"playCount",1},{"searchId","p_card_search-playing"},{"turn",1},{"isPassingTurnStart",true}});
        }else{
            row["hand"]={6,10,1};row["deck"]={14,7,2,8,11};row["grave"]={12,5};
            card(6,"p_card-03-men-3_063",0);card(10,"p_card-03-men-3_062",0);
            card(1,"p_card-03-ido-3_163",1);card(14,"p_card-03-act-0_047",0);
            card(7,"p_card-03-men-1_051",1);card(2,"p_card-00-sup-3_152",1);
            card(8,"p_card-03-men-2_076",1);card(11,"p_card-00-sup-3_088",1);
            card(12,"p_card-03-act-3_056",1);card(5,"p_card-03-act-3_053",1);
            row["idolStatusType"]=2;row["idolStatusStep"]=2;
            row["statusList"].push_back({{"class","FullPowerPointStatusEffect"},{"value",6}});
        }
        for(const auto& id:row.at("hand")){
            const auto& x=row.at("cards").at(id.dump());
            row["currentTurnHandCardList"].push_back({{"id",x.at("id")},{"upgradeCount",x.at("up")}});
        }
        Position p(row);
        auto* c=p.core.get();
        expect("play",session_step(c,0,mixed?2:1),0);
        expect("next turn",c->g.st.turn,mixed?2:4);
        for(const auto& [instance,slot]:p.slots){
            const auto& cd=c->g.cards[slot];
            std::vector<string> actual,want;
            for(int i=0;i<cd.n_grows;++i)actual.push_back(p.db.label(cd.grows[i]));
            if(mixed&&instance==5)want.assign(2,"g_effect-lesson_add-50");
            if(mixed&&instance==19)want.assign(2,"g_effect-cost_add-8");
            if(!mixed&&(instance==5||instance==12))want.push_back("g_effect-lesson_add-4");
            expect("instance "+to_string(instance),actual,want);
        }
    }
    auto growth=[&](const string& what,const Json& got,const Json& want){
        tests.push_back({{"case","growth "+what},{"actual",got},{"expected",want},{"ok",got==want}});
    };
    {
        ++scenarios;
        Json row=base;
        row["planType"]=3;
        row["cards"]["1"]["id"]="p_card-02-men-100_008";
        row["currentTurnHandCardList"][0]["id"]="p_card-02-men-100_008";
        row["cards"]["2"]["id"]="p_card-02-act-0_009";
        row["cards"]["3"]["id"]="p_card-02-men-2_008";
        row["statusList"].push_back({{"class","ReviewStatusEffect"},{"value",6}});
        row["currentTurnStartStatusList"]={"Review:6"};
        Position p(row);
        growth("review source play",session_step(p.core.get(),0,0),0);
        const auto& yes=p.core->g.cards[p.slots.at(2)];
        const auto& no=p.core->g.cards[p.slots.at(3)];
        growth("direct review",yes.n_grows==1&&p.db.label(yes.grows[0])=="g_effect-review_add-6",true);
        growth("block and motivation only",no.n_grows,0);
    }
    const auto& m=*master.core->M;
    // Test the effect and cost predicates separately from search eligibility.
    // Some growth types only occur in customizations in the current master.
    for(auto [kind,target]:std::initializer_list<std::pair<int,int>>{
            {1,1},{2,1},{3,19},{4,19},{5,3},{6,3},{7,49},{8,49},{16,2},{18,10},
            {20,31},{22,42},{26,129},{28,5},{50,19},{51,125},{52,124}}){
        ++scenarios;
        Resolved card{};
        card.n_play=1;
        auto accepts=[&](int type){
            for(int k=0;k<m.n_effects;++k)if(m.effects[k].type==type){
                card.play[0].effect=m.effects[k].id;
                return card_accepts_grow(master.core.get(),&card,kind);
            }
            throw Error("missing effect type "+to_string(type));
        };
        const auto name="type "+to_string(kind);
        growth(name+" direct",accepts(target),1);
        growth(name+" unrelated",accepts(kind==1||kind==2?19:21),0);
    }
    // 53 has no current master entry but is the inverse of 54 in the client.
    for(auto [kind,cost]:std::initializer_list<std::pair<int,int>>{
            {12,0},{13,0},{14,-1},{15,-1},{40,1},{41,1},{42,2},{43,2},
            {44,3},{45,3},{46,4},{47,4},{48,5},{49,5},{53,6},{54,6}}){
        ++scenarios;
        int hits=0,errors=0;
        Resolved card{};
        for(int i=0;i<m.n_cards;++i){
            card.row=i;
            const auto& def=m.cards[i];
            const int actual=def.force>0?-1:def.cost_type;
            hits+=actual==cost;
            errors+=card_accepts_grow(master.core.get(),&card,kind)!=(actual==cost);
        }
        growth("cost type "+to_string(kind)+" has targets",hits>0,true);
        growth("cost type "+to_string(kind)+" mismatches",errors,0);
    }
    return {{"scenarios",scenarios},{"assertions",tests.size()-start},{"pools",pools},
            {"forced",forced},{"empty",empty}};
}
} // namespace ExamMobile
