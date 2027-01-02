#pragma once
#include <set>

namespace ExamMobile {
inline Json CheckSelectionBudget(const Json& data,Json& tests){
    const auto before=tests.size();
    int scenarios=0;
    string label;
    auto scenario=[&](const string& name,auto run){
        ++scenarios;
        label="Selection budget "+name+" ";
        try{run();}
        catch(const std::exception& ex){
            tests.push_back({{"case",label+"replay"},{"error",ex.what()},{"ok",false}});
        }
    };
    auto expect=[&](const string& name,int64_t actual,int64_t expected){
        tests.push_back({{"case",label+name},{"actual",actual},{"expected",expected},{"ok",actual==expected}});
    };
    const string hold="e_effect-exam_card_move-p_card_search-deck_grave-hold-select-0_2";
    // 本領発揮, 2 full power points. Keep another action so that the held
    // cards can be checked before the next turn returns them to the hand.
    auto snapshot=[&](int size,bool repeat=false){
        auto row=data.at("tops").at(1);
        row.update(Json{{"mode","Tower"},{"settingId",""},{"turn",1},{"limitTurn",4},{"planType",4},
                        {"currentParameterType",1},{"turnTargetStatusParameterTypeList",{1,2,3,1}},
                        {"stamina",40},{"maxStamina",40},{"judgeParameter",0},{"playableValueAddCount",1},
                        {"hand",{1}},{"deck",Json::array()},{"grave",Json::array()},{"hold",Json::array()},
                        {"lost",Json::array()},{"remove",Json::array()},{"drinkList",Json::array()},
                        {"cards",Json::object()},{"currentTurnHandCardList",Json::array()},
                        {"statusList",Json::array({Json{{"class","FullPowerPointStatusEffect"},{"value",4}}})}});
        if(repeat)row["statusList"].push_back({{"class","PlayCountBuffStatusEffect"},{"playCount",1},
            {"count",1},{"searchId","p_card_search-n-r-sr-ssr-playing"}});
        row["cards"]["1"]={{"id","p_card-03-men-3_060"},{"up",0}};
        row["currentTurnHandCardList"].push_back({{"id","p_card-03-men-3_060"},{"upgradeCount",0}});
        const char* candidates[]={"0_014","0_020","0_021","0_042","0_043","0_047","0_048",
                                  "1_038","1_040","1_041","1_042","1_043","1_044","1_046",
                                  "1_072","1_073","2_063","2_065","2_067"};
        for(int i=0;i<size;++i){
            row["deck"].push_back(i+2);
            row["cards"][to_string(i+2)]={{"id",string("p_card-03-act-")+candidates[i]},{"up",0}};
        }
        return row;
    };
    auto count=[](int n){return 1+n+n*(n-1)/2;};
    auto active=[](){return true;};
    for(int n:{15,16,17,19})for(int cap:{128,512}){
        scenario("hold "+to_string(n)+" cap="+to_string(cap),[&]{
            auto row=snapshot(n);
            Position p(row);
            int attempts=0,amounts[3]{},early[3]{};
            unsigned front=0;
            std::map<unsigned,int> seen;
            auto record=[&](const Core& child,const BindLog& log){
                if(log.n_selects!=1)throw Error("expected one hold prompt");
                const auto& pick=log.selects[0];
                if(pick.effect!=p.db.id(hold)||pick.n_cand!=n||pick.n_picked<0||pick.n_picked>2||
                   child.g.zone_n[Z_HOLD]!=pick.n_picked)throw Error("incorrect hold request or outcome");
                unsigned mask=0;
                for(int i=0;i<pick.n_picked;++i){
                    int id=pick.picked[i].n;
                    if(pick.picked[i].g||id<2||id>=n+2||(i&&id<=pick.picked[i-1].n)||
                       child.g.cards[child.g.zone[Z_HOLD][i]].number.n!=id)
                        throw Error("invalid or reordered selection");
                    mask|=1u<<(id-2);
                }
                if(attempts<3){++early[pick.n_picked];front|=mask;}
                ++attempts;
                ++amounts[pick.n_picked];
                if(++seen[mask]!=1)throw Error("duplicate combination");
            };
            const auto done=visitSelections(*p.core,0,0,cap,active,record);
            const int tries=std::min(cap,count(n));
            expect("complete exactly when budget permits",done,count(n)<=cap);
            expect("attempts",attempts,tries);
            expect("one skip",amounts[0],1);
            expect("all singletons",amounts[1],n);
            expect("remaining pairs",amounts[2],tries-n-1);
            expect("all sizes in three visits",early[0]&&early[1]&&early[2],1);
            expect("both ends sampled early",(front&1)&&(front&(1u<<(n-1))),1);
            expect("root unchanged",p.core->g.zone_n[Z_DECK]==n&&!p.core->g.zone_n[Z_HOLD]&&!p.core->blog,1);
        });
    }
    scenario("main dialog beyond 128",[&]{
        auto before=snapshot(19);
        before.update({{"game",9266},{"phase",6},{"session",77},{"seed",93},{"examCardPlayCount",0}});
        Json dialog={{"selectorOrigin",before},{"selectorSerial",1},{"selectorPlayed",1},{"phase",6},
            {"selectorCards",before.at("deck")},{"selectorEffectId",hold},{"mode","Tower"},{"game",9266},
            {"turn",1},{"seed",93},{"session",77},{"examCardPlayCount",1}};
        auto restored=selectorRoot(dialog);
        Position p(restored);SelectorCommand cmd(p);
        auto root=std::make_unique<Core>(*p.core);auto trace=std::make_unique<SelectionTrace>();
        std::set<Json> observed;
        do{
            trace->begin();*p.core=*root;Json group;
            if(!resumeSelector(p,cmd,*trace,0,2,group))throw Error("hold resume");
            observed.insert(group.at("selected"));
        }while(trace->advance());
        expect("all 191 answers",observed.size(),count(19));
        dialog["turn"]=2;
        bool rejected=false;
        try{selectorRoot(dialog);}catch(const Error&){rejected=true;}
        expect("stale dialog",rejected,1);
    });
    // Every size 1..3 is legal here. This isolates the positive-minimum
    // rule even when the current master has only fixed-size mandatory picks.
    scenario("positive minimum",[&]{
        std::array<int,256> seen{};
        int sizes[4]{},early[4]{};
        for(int i=0;i<92;++i){
            SelectionCursor cursor{i,8,1,3};
            int64_t picked[GKMS_MAX_SMALL]{};
            bool more=false;
            int size=cursor.answer(picked,more);
            if(size<1||size>3||more!=(i<91))throw Error("invalid size or end marker");
            unsigned mask=0;
            for(int j=0;j<size;++j){
                if(picked[j]<0||picked[j]>=8||(j&&picked[j-1]>=picked[j]))throw Error("invalid subset");
                mask|=1u<<picked[j];
            }
            if(++seen[mask]!=1)throw Error("repeated subset");
            if(i<3)++early[size];
            ++sizes[size];
        }
        expect("sizes in first three visits",early[1]&&early[2]&&early[3],1);
        expect("singles",sizes[1],8);
        expect("pairs",sizes[2],28);
        expect("triples",sizes[3],56);
    });
    // Each first pick removes its targets from the second search. The first
    // group must vary even before a single subtree has been exhausted.
    for(int cap:{6,62,63,128})scenario("repeat cap="+to_string(cap),[&]{
        const auto row=snapshot(4,true);
        Position p(row);
        int visits=0;
        unsigned early[2]{};
        std::array<int,256> seen{};
        const bool done=visitSelections(*p.core,0,0,cap,active,[&](const Core&,const BindLog& log){
            if(log.n_selects!=2)throw Error("missing repeat");
            unsigned path=0,remaining=15;
            for(int group=0;group<2;++group){
                const auto& e=log.selects[group];
                if(e.effect!=p.db.id(hold)||e.n_picked<0||e.n_picked>2)throw Error("unexpected repeat prompt");
                auto bit=[](const CardNo& card){
                    if(card.g||card.n<2||card.n>5)throw Error("invalid candidate");
                    return 1u<<(card.n-2);
                };
                unsigned pool=0,pick=0;
                for(int i=0;i<e.n_cand;++i)pool|=bit(e.cand[i]);
                if(pool!=remaining)throw Error("stale candidate set");
                for(int i=0;i<e.n_picked;++i){
                    const auto chosen=bit(e.picked[i]);
                    if(!(remaining&chosen))throw Error("reused card");
                    remaining^=chosen;
                    pick|=chosen;
                }
                if(visits<6)early[group]|=1u<<e.n_picked;
                path=(path<<4)|pick;
            }
            if(++seen[path]!=1)throw Error("repeated path");
            ++visits;
        });
        const int total=count(4)+4*count(3)+6*count(2);
        expect("completion",done,cap>=total);
        expect("unique legal paths",visits,std::min(total,cap));
        expect("all sizes at first prompt",early[0],7);
        expect("all sizes at second prompt",early[1],7);
    });
    scenario("cancellation",[&]{
        const auto row=snapshot(19,true);
        Position p(row);
        int calls=0;
        auto record=[&](const Core&,const BindLog&){++calls;};
        expect("zero budget",visitSelections(*p.core,0,0,0,active,record),0);
        expect("nothing visited",calls,0);
        expect("cancelled",visitSelections(*p.core,0,0,128,[&]{return calls<4;},record),0);
        expect("stopped promptly",calls,4);
    });
    scenario("decision equivalence",[&]{
        const auto row=snapshot(5);
        Position p(row);
        const auto key=decisionKey(*p.core);
        auto c=std::make_unique<Core>();
        core_copy(c.get(),p.core.get());
        expect("copied state",decisionKey(*c)==key,1);
        c->g.zone[Z_DECK][zlen(c.get(),Z_DECK)]=77;
        expect("inactive slots",decisionKey(*c)==key,1);
        ++c->g.rng;
        expect("random stream",decisionKey(*c)!=key,1);
        --c->g.rng;
        std::swap(c->g.zone[Z_DECK][0],c->g.zone[Z_DECK][1]);
        expect("ordered deck",decisionKey(*c)!=key,1);
        core_copy(c.get(),p.core.get());c->reserved_drinks=1;
        expect("reserved drinks",decisionKey(*c)!=key,1);
        core_copy(c.get(),p.core.get());c->played_slots.word[0]^=1;
        expect("per-instance plays",decisionKey(*c)!=key,1);
        core_copy(c.get(),p.core.get());++c->g.st.score_vocal;
        expect("score split",decisionKey(*c)!=key,1);
        core_copy(c.get(),p.core.get());++c->g.st.stamina;
        expect("stamina",decisionKey(*c)!=key,1);
        core_copy(c.get(),p.core.get());++c->force_turn_end;
        expect("turn end",decisionKey(*c)!=key,1);
        int checks=0;
        HybridStats stats;
        beamSearch(p,false,8,stats,[&]{return ++checks<4;},[](const Route&,RouteValue){});
        expect("cancelled beam",stats.beamLayers,0);
        expect("unchanged observation",decisionKey(*p.core)==key,1);
    });
    scenario("diverse frontier",[&]{
        std::vector<BeamNode> candidates;
        for(int i=0;i<12;++i){
            BeamNode node;
            node.path.push_back(uint16_t(i));
            node.rank[0]=100-i;
            if(i==11)node.rank[1]=100;
            if(i==10)node.rank[2]=50;
            candidates.push_back(std::move(node));
        }
        const auto kept=retainDiverse(candidates,3);
        expect("score",kept.at(0).path.at(0),0);
        expect("setup",kept.at(1).path.at(0),11);
        expect("actions",kept.at(2).path.at(0),10);
    });
    return {{"assertions",tests.size()-before},{"scenarios",scenarios}};
}
} // namespace ExamMobile
