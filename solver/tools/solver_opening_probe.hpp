#pragma once
namespace ExamMobile {
inline int CheckOpeningDecisions(const Json& data,Json& tests){
    const auto& seed=data.at("tops").at(1);
    int scenarios=0;
    auto scenario=[&](const string& label,const string& item,auto check){
        ++scenarios;
        auto expect=[&](const string& property,const Json& actual,const Json& expected){
            Json test{{"case","Selector "+label+" "+property},{"actual",actual},{"expected",expected},
                      {"ok",actual==expected},{"evidence","commandResume"}};
            for(const auto& source:data.at("phaseSelections"))if(!item.empty()&&str(source,"id")==item){
                test["sourceKey"]=source.at("key");test["id"]=source.at("effect");test["phase"]=source.at("phase");
                test["table"]="effects";break;
            }
            tests.push_back(std::move(test));
        };
        try{check(expect);}catch(const std::exception& e){expect("command",e.what(),"successful");}
    };
    const string planner="pitem_01-2-170-refine",board="pitem_01-1-099-refine";
    auto build=[&](bool discard){
        auto row=seed;
        row["turn"]=1;row["session"]=388;row["game"]=7;
        row["phase"]=discard?4:3;row["currentParameterType"]=2;
        row["currentTurnHandCardList"]=Json::array();
        row["hand"]=discard?Json::array({1,2,3}):Json::array();
        row["deck"]=Json::array();row["cards"]=Json::object();
        for(int i=1;i<=19;++i){
            if(!discard||i>3)row["deck"].push_back(i);
            row["cards"][to_string(i)]={{"id","p_card-00-act-0_001"},{"up",0},{"name","基础"},
                                        {"isInitial",i==1||i==6},{"playCount",0}};
        }
        row["selectorCards"]=row[discard?"hand":"deck"];
        std::reverse(row["selectorCards"].begin(),row["selectorCards"].end());
        const auto& item=discard?board:planner;
        const string enchant=discard?"enchant-p_item_effect_01-1-099-refine-enc01":"enchant-p_item_effect_01-2-170-refine-enc01";
        row["selectorEnchantUid"]=14;row["selectorItemId"]=item;
        row["itemList"]=Json::array({Json{{"id",item},{"name",discard?"迷你白板":"TOPS计划表"},{"fireCount",1},{"fireLimit",1}}});
        row["statusList"]=Json::array({Json{{"class","TriggerEffectStatusEffect"},{"uid",14},
            {"triggerItemId",item},{"statusEnchantId",enchant},{"count",0},{"isCountLimited",true}}});
        return row;
    };
    auto zone=[](const Core& c,int z){
        Json ids=Json::array();
        for(int i=0;i<zlen(&c,z);++i)ids.push_back(c.g.cards[zget(&c,z,i)].number.n);
        return ids;
    };
    scenario("pre-deal all answers",planner,[&](auto expect){
        auto row=build(false);
        Position p(row);
        SelectorCommand cmd(p);
        auto copy=std::make_unique<Core>(*p.core);
        auto log=std::make_unique<SelectionTrace>();
        std::set<int> answers;
        bool draws=true,sameRng=true,once=true;
        do{
            *p.core=*copy;log->begin();Json group;
            if(!resumeSelector(p,cmd,*log,0,1,group))throw Error("opening was rejected");
            const auto& selected=group.at("selected");
            const int card=selected.empty()?0:selected.at(0).get<int>();
            answers.insert(card);
            const int third=card==0||card==1||card==6?2:card;
            const auto expected=card==6?Json::array({1,6,third}):Json::array({6,1,third});
            draws&=zone(*p.core,Z_HAND)==expected&&zlen(p.core.get(),Z_DECK)==16;
            sameRng&=p.core->g.rng==copy->g.rng;
            once&=p.core->g.st.turn==1&&log->n_selects==1&&!p.core->g.st._in_turn_start;
        }while(log->advance(128));
        expect("skip plus 19 instances",answers.size(),20);
        expect("reverse initials then fill only missing cards",draws,true);
        expect("preserve shuffle state",sameRng,true);
        expect("no extra turn or repeat prompt",once,true);
    });
    scenario("opening with existing hand",planner,[&](auto expect){
        auto row=build(false);
        row["hand"]=Json::array({19});row["deck"].erase(18);row["selectorCards"].erase(0);
        Position p(row);SelectorCommand cmd(p);
        auto log=std::make_unique<SelectionTrace>();log->begin();Json result;
        expect("applied",resumeSelector(p,cmd,*log,0,1,result),true);
        expect("no fourth draw",zone(*p.core,Z_HAND),Json::array({19,6,1}));
    });
    scenario("discard then refill",board,[&](auto expect){
        auto row=build(true);Position p(row);SelectorCommand cmd(p);
        auto copy=std::make_unique<Core>(*p.core);
        auto log=std::make_unique<SelectionTrace>();
        std::set<Json> answers;
        bool refilled=true;
        do{
            *p.core=*copy;log->begin();Json group;
            if(!resumeSelector(p,cmd,*log,0,3,group))throw Error("refill was rejected");
            const auto& picks=group.at("selected");
            answers.insert(picks);
            refilled&=zlen(p.core.get(),Z_HAND)==3&&size_t(zlen(p.core.get(),Z_GRAVE))==picks.size()&&
                size_t(zlen(p.core.get(),Z_DECK))+picks.size()==16;
        }while(log->advance(128));
        expect("all optional subsets",answers.size(),8);
        expect("replenish to three exactly once",refilled,true);
    });
    scenario("reject stale data",planner,[&](auto expect){
        auto row=build(false);row["selectorCards"].erase(1);
        Position p(row);SelectorCommand cmd(p);auto trace=std::make_unique<SelectionTrace>();
        trace->begin();Json group;
        expect("changed candidate list",resumeSelector(p,cmd,*trace,0,1,group),false);
        row=build(false);row["selectorEffectId"]="e_effect-exam_card_move-p_card_search-hand-grave-select-0_3";
        bool rejected=false;
        try{Position q(row);SelectorCommand mismatched(q);}catch(const Error&){rejected=true;}
        expect("wrong source",rejected,true);
        int sent=0;
        SolveSelector(row,0,1,[]{return false;},[&](Json){++sent;});
        expect("cancelled request",sent,0);
    });
    scenario("search from modal",planner,[&](auto expect){
        auto row=build(false);row["limitTurn"]=2;
        const auto old=preferredSeconds.exchange(1);
        struct Reset {int value;~Reset(){preferredSeconds=value;}} reset{old};
        Json latest;
        SolveSelector(row,0,1,[]{return true;},[&](Json result){latest=std::move(result);});
        expect("candidate verified before main",field(latest,"group").is_object(),true);
        expect("nonnegative terminal score",num(latest,"score",-1)>=0,true);
        expect("all distinct opening choices",num(latest,"choices"),20);
        Position p(row);auto plan=takeSelectorPlan(p);
        expect("tail available for live verification",plan&&!plan->path.empty(),true);
        expect("single consumer",!takeSelectorPlan(p),true);
    });
    scenario("latte same name different growth","",[&](auto expect){
        Json row=seed;
        const auto grows=Json::array({"g_effect-lesson_buff_add-6","g_effect-lesson_count_add-2"});
        row["cards"]["4"]["affectGrowEffectIdList"]=grows;
        row["cards"]["8"]=row["cards"]["4"];
        row["cards"]["8"]["affectGrowEffectIdList"].clear();
        Position p(row);
        for(int n:{4,8}){
            const auto ref=p.core->g.cards[p.slots.at(n)].number;
            expect("instance "+to_string(n),selectionTrait(p,ref),n==4?"集中+6·次数+2":"");
        }
    });
    return scenarios;
}
}
