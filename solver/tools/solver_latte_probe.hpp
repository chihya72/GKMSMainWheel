#pragma once
#include <set>

namespace ExamMobile {
// Synthetic Refine audition. No account data, player RNG, or captured deck.
// The second drink affects an existing copy and a generated copy in hand.
// Two more generated copies are drawn afterwards.
inline Json CheckLatte(const Json& data,Json& tests){
    const string create="pdrink_01-2-011",salt="pdrink_01-2-012";
    const string alpha="p_card-01-ref-1_099",grow="g_effect-lesson_buff_add-3";
    const Json first{{"id",create},{"name","太妃榛果拿铁"}};
    const Json second{{"id",salt},{"name","海盐坚果拿铁"}};
    const Json copy{{"id",alpha},{"up",0},{"isEndTurnLost",true}};
    const auto start=tests.size();
    int scenarios=0,replays=0,rejections=0,generated=0,enriched=0;
    int selectionPairs=0,selectionSearches=0,selectionLimits=0;
    int64_t selectionTrials=0;
    string label;
    auto expect=[&](const string& name,int64_t actual,int64_t expected,const string& drink=""){
        Json check{{"case","TOPS latte "+label+" "+name},{"actual",actual},
                   {"expected",expected},{"ok",actual==expected}};
        if(!drink.empty()){check["table"]="drinks";check["id"]=drink;}
        tests.push_back(std::move(check));
    };
    auto scenario=[&](const string& name,auto run){
        label=name;++scenarios;
        try{run();}
        catch(const std::exception& e){
            tests.push_back({{"case","TOPS latte "+name},{"ok",false},{"error",e.what()}});
        }
    };
    auto opening=[](Json& row){
        row["currentTurnHandCardList"]=Json::array();
        for(const auto& n:row.at("hand")){
            const auto& card=row.at("cards").at(n.dump());
            row["currentTurnHandCardList"].push_back({{"id",card.at("id")},{"upgradeCount",card.at("up")}});
        }
    };
    auto snapshot=[&](bool consumed){
        auto row=data.at("tops").at(1);
        row.update(Json{{"seed",517},{"random",2000011508},{"turn",2},{"limitTurn",5},
            {"currentParameterType",1},{"turnTargetStatusParameterTypeList",{1,1,1,1,1}},
            {"refineSectionNumber",2},{"vocalBonusPermil",1000},{"examCardPlayCount",2},
            {"judgeParameter",3999},{"judgeParameterVocal",3999},{"block",80},
            {"auditionNpcDataList",Json::array({Json{{"currentScore",0},{"scoreList",{0,0,0,0,4000}}}})},
            {"cards",Json::object()},{"hand",{1,2,3}},{"deck",Json::array()},
            {"grave",{18,19,20}},{"lost",{21}},{"refineMissions",Json::array()}});
        for(int n=1;n<=21;++n){
            row["cards"][to_string(n)]={{"id","p_card-00-act-0_001"},{"up",0}};
            if(n>=4&&n<=17)row["deck"].push_back(n);
        }
        // Existing copies in both grave and lost are never candidates for a
        // new instance. The three fresh IDs deliberately do not sort by age.
        for(int n:{2,3,4,5,8,9,13,14,18,21})row["cards"][to_string(n)]=copy;
        row["drinkList"]=consumed?Json::array({second}):Json::array({first,second});
        if(consumed)for(int n:{31,44,22}){
            row["cards"][to_string(n)]=copy;
            row["grave"].push_back(n);
        }
        auto& status=row["statusList"]=Json::array();
        status.push_back({{"class","LessonBuffStatusEffect"},{"value",consumed?8:4}});
        status.push_back({{"class","LessonBuffAdditiveFixStatusEffect"},{"value",2}});
        status.push_back({{"class","TriggerEffectStatusEffect"},{"triggerItemId","pitem_01-1-071-refine"},
            {"statusEnchantId","enchant-p_item_effect_01-1-071-refine-enc01"},
            {"limitCountInTurn",1},{"limitCountInTurnRemain",consumed?0:1}});
        int number=0;
        for(const char* suffix:{"068","002","036"}){
            const auto key=string("e_trigger-refine_plan1-exam_mission-")+suffix;
            status.push_back({{"class","TriggerMissionStatusEffect"},{"triggerId",key},{"achieveCount",0}});
            ++number;
            row["refineMissions"].push_back({{"number",number},{"produceExamTriggerId",key},
                {"resourceType",14},{"thresholdTriggerCount",1},{"quantity",number==3?2:1}});
        }
        opening(row);
        return row;
    };
    // T2 uses five actions, T3 and T4 three each. The last three rows of
    // the grave before refill are 1/6/7, 10/11/12 and 15/16/17.
    const Route path{0,0x201,0x201,0x201,0x201,0x200,
                     0x200,0x200,0x200,0x200,0x200,0x200,
                     0,0x200,0x200,0x201,0x201,0x200};
    const Route afterFirst(path.begin()+1,path.end()),afterSecond(path.begin()+13,path.end());
    auto finish=[&](const Position& p,const Route& route,Plan& plan,const Plan* prior=nullptr,size_t offset=0){
        ReplayFailure failure;
        string why;
        auto result=replay(p,route,false,&plan,prior,offset,&why,&failure);
        if(!result.is_object()||plan.before.size()!=route.size())
            throw Error("latte replay "+why+" at "+to_string(failure.step)+
                        " expected "+to_string(failure.expected)+" actual "+to_string(failure.actual));
        ++replays;
        return result;
    };
    auto boost=[&](Json& row,int n){
        auto& card=row["cards"][to_string(n)];
        card["affectGrowEffectIdList"]={grow};
        card["growEffectIdList"]={grow};
    };
    auto gain=[](const Plan& p,size_t i){return p.before.at(i+1).focus-p.before.at(i).focus;};
    for(int slot:{0,1})scenario("generate from slot "+to_string(slot+1),[&]{
        auto before=snapshot(false),after=snapshot(true);
        if(slot)std::swap(before["drinkList"][0],before["drinkList"][1]);
        auto route=path;
        route[0]=uint16_t(slot);
        Position origin(before),live(after);
        Plan plan;
        const auto predicted=finish(origin,route,plan);
        expect("opening is drink",num(predicted,"nextKind"),1);
        expect("opening slot",num(predicted,"nextSlot"),slot);
        const auto& created=plan.before.at(1);
        expect("three new cards",created.generated,3,create);
        generated+=created.generated;
        expect("one card-add trigger",created.focus,8);
        expect("one remaining drink",created.drinks.size(),1);
        expect("remaining drink is salt",created.drinks.at(0),origin.db.id(salt));
        expect("unchanged hand",created.hand==plan.before.at(0).hand,1);
        expect("creation preserves RNG",created.rng,plan.before.at(0).rng);
        expect("refill reached",plan.before.at(12).turn,5);
        expect("first generated instance needed at step 14",plan.before.at(14).hand.at(0)[0],1);
        expect("generated namespace",plan.before.at(14).hand.at(0)[1],1);
        const auto observed=Checkpoint(*live.core);
        expect("post-drink state matches prediction",created.changes(observed).empty(),1);
        if(!plan.align(1,observed))throw Error("matching post-drink snapshot rejected");
        Plan resumed;
        const auto result=finish(live,afterFirst,resumed,&plan,1);
        expect("inherited score",num(result,"score"),num(predicted,"score"));
        expect("inherited stamina",num(result,"hp"),num(predicted,"hp"));
        expect("no drink left",num(result,"drinks"),0);
        expect("missions retained",field(result,"tops")==field(predicted,"tops"),1);
        expect("mission completion",num(field(result,"tops"),"completed"),3);
        expect("existing copy first",resumed.before.at(12).hand.at(0)[0],18);
        expect("second drawn copy",resumed.before.at(13).hand.at(0)[0],31);
        expect("later drawn copy",resumed.before.at(14).hand.at(1)[0],22);
        expect("final drawn copy",resumed.before.at(15).hand.at(1)[0],44);
        expect("salt does not play a card",resumed.before.at(11).played,resumed.before.at(12).played);
        expect("growth on first hand copy",gain(resumed,12),6,salt);
        expect("growth on second hand copy",gain(resumed,13),6,salt);
        expect("later draw not boosted",gain(resumed,14),3,salt);
        expect("final draw not boosted",gain(resumed,15),3,salt);
        enriched+=int(gain(resumed,12)==6)+int(gain(resumed,13)==6);
        // The initial route numbers bottles from the start. Resuming from
        // the new inventory must use the one remaining slot.
        expect("renumbered bottle",result.at("route").at(11).get<string>().find("第 1 瓶")!=string::npos,1);
    });
    scenario("sea salt restoration",[&]{
        auto after=snapshot(true);
        Position live(after);
        Plan plan;
        const auto result=finish(live,afterFirst,plan);
        const auto& point=plan.before.at(12);
        auto row=after;
        row["turn"]=5;row["hand"]={18,31,16};row["grave"]=Json::array();
        row["deck"]={22,44,6,11,19,12,7,17,15,10,20,1};
        row["lost"]={21,2,3,4,5,8,9,13,14};
        row["random"]=point.rng;row["block"]=point.block;
        row["judgeParameter"]=row["judgeParameterVocal"]=point.score;
        row["examCardPlayCount"]=13;row["drinkList"]=Json::array();
        auto& statuses=row["statusList"];
        statuses[0]["value"]=32;statuses[2]["limitCountInTurnRemain"]=1;
        statuses[3]["achieveCount"]=1;statuses[4]["achieveCount"]=3;statuses[5]["achieveCount"]=1;
        opening(row);
        for(int count:{0,1,2}){
            auto scene=row;
            if(count>=1)boost(scene,18);
            if(count>=2)boost(scene,31);
            Position restored(scene);
            Plan applied,prior=plan;
            // Identity is known here. Re-evaluate the actual growth, even if
            // only one copy is enhanced or the old prediction was wrong.
            if(!prior.align(12,Checkpoint(*restored.core)))throw Error("known instances rejected");
            const auto end=finish(restored,afterSecond,applied,&prior,12);
            const auto prefix=to_string(count)+" enhanced ";
            expect(prefix+"first focus gain",gain(applied,0),count>=1?6:3);
            expect(prefix+"second focus gain",gain(applied,1),count>=2?6:3);
            expect(prefix+"future draw",gain(applied,2),3);
            // +3 focus from the first copy scores on four following plays,
            // +3 from the second on three. All turns use the 1000‰ bonus.
            expect(prefix+"fresh score",num(end,"score"),num(result,"score")-(count==0?21:count==1?9:0));
            expect(prefix+"reward",num(field(end,"tops"),"reward"),4);
        }
    });
    // A fresh replay must remain playable in each counterexample. The old
    // route cannot claim the changed instance as one of the three it created.
    auto reject=[&](const string& name,auto change){
        scenario(name,[&]{
            auto before=snapshot(false),after=snapshot(true);
            change(after);
            Position origin(before),live(after);
            Plan plan,fresh;
            finish(origin,path,plan);
            finish(live,afterFirst,fresh);
            const bool bound=plan.align(1,Checkpoint(*live.core));
            const bool inherited=bound&&replay(live,afterFirst,false,nullptr,&plan,1).is_object();
            expect("changed generated set not inherited",inherited,0);
            if(!inherited)++rejections;
        });
    };
    reject("different growth",[&](Json& row){boost(row,31);});
    reject("different upgrade",[](Json& row){row["cards"]["31"]["up"]=1;});
    reject("existing copy in wrong zone",[](Json& row){
        std::swap(row["grave"][3],row["lost"][0]);
    });
    const string effect="e_effect-exam_add_grow_effect-p_card_search-deck-p_card-01-ref-1_099-select-0_2-"
                        "g_effect-lesson_buff_add-6-g_effect-lesson_count_add-2";
    const Json completion{{"id","p_card-01-ref-2_121"},{"up",1},{"name","完成度α+"},
        {"customizeOtherSideIdList",{"p_card_custom-refine_plan1-043"}},{"customizeOtherSideCountList",{1}}};
    using Ids=std::vector<int>;
    // The capture can supply distinct display names. Verify their association
    // with instances independently of the position of a prompt in the route.
    auto checkGroups=[&](const Json& result,const Json& row,const Ids& candidates,
                         const Ids& firstPick,const Ids& secondPick){
        if(str(result,"actionText")!="出第 1 张「完成度α+」")throw Error("missing standalone completion action");
        const auto& groups=result.at("selectionGroups");
        if(!groups.is_array()||groups.size()!=2)throw Error("expected two selection prompts");
        for(size_t i=0;i<2;++i){
            const auto& g=groups.at(i);
            const auto& desired=i?secondPick:firstPick;
            const auto selected=g.at("selected").get<Ids>();
            const auto& names=g.at("names");
            if(str(g,"effect")!=effect||num(g,"min",-1)!=0||num(g,"max",-1)!=2||
               g.at("candidates")!=Json(candidates)||!names.is_array()||names.size()!=selected.size()||
               !std::is_permutation(desired.begin(),desired.end(),selected.begin(),selected.end()))
                throw Error("wrong selection group "+to_string(i+1)+" "+g.dump());
            for(size_t j=0;j<selected.size();++j){
                const auto& name=names.at(j);
                if(!name.is_string()||name.get_ref<const string&>().empty()||
                   (selected[j]>0&&name!=row.at("cards").at(to_string(selected[j])).at("name")))
                    throw Error("wrong label for selected instance "+to_string(selected[j]));
            }
        }
    };
    // The third alpha has the lowest instance number, so greedy selection
    // prefers it. It is sixth in the deck and cannot be drawn before the exam
    // ends. Only the two reachable copies can improve the terminal score.
    auto decision=[&]{
        auto row=data.at("tops").at(1);
        row.update(Json{{"game",4108},{"seed",7165},{"random",7165},{"turn",11},{"limitTurn",12},
            {"block",40},{"currentParameterType",1},{"turnTargetStatusParameterTypeList",std::vector<int>(12,1)},
            {"vocalBonusPermil",1000},{"hand",{4}},{"deck",{33,32,6,7,8,31}},{"cards",Json::object()},
            {"statusList",Json::array({Json{{"class","PlayCountBuffStatusEffect"},{"playCount",1},
                {"count",1},{"searchId","p_card_search-n-r-sr-ssr-playing"}}})}});
        row["cards"]["4"]=completion;
        for(int n:{6,7,8})row["cards"][to_string(n)]={{"id","p_card-00-act-0_001"},{"up",0}};
        for(int n:{31,32,33}){
            auto& card=row["cards"][to_string(n)]=copy;
            card["name"]="适应力α "+to_string(n);
        }
        opening(row);
        return row;
    };
    scenario("off-route second activation",[&]{
        auto before=decision();
        before.update({{"session",207},{"phase",6},{"examCardPlayCount",11}});
        Json modal={{"phase",6},{"selectorOrigin",before},{"selectorSerial",1},{"selectorPlayed",4},
            {"selectorEffectId",effect},{"selectorCards",{31,32,33}},{"examCardPlayCount",12},
            {"selectorAnswered",Json::array({Json{{"effect",effect},{"ids",{31,32}}}})}};
        for(auto k:{"game","turn","seed","session","mode"})modal[k]=before.at(k);
        auto row=selectorRoot(modal);Position p(row);SelectorCommand cmd(p);
        auto root=std::make_unique<Core>(*p.core);
        auto log=std::make_unique<SelectionTrace>();std::set<Json> answers;
        do{
            *p.core=*root;log->begin();Json group;
            if(!resumeSelector(p,cmd,*log,0,2,group))throw Error("second dialog did not resume");
            expect("prior locked",log->selects[0].n_picked==2&&
                log->selects[0].picked[0].n+log->selects[0].picked[1].n==63,1);
            answers.insert(group.at("selected"));
        }while(log->advance());
        expect("remaining answers",answers.size(),7);
        modal["selectorAnswered"][0]["ids"]={31,999};
        auto bad=selectorRoot(modal);Position q(bad);SelectorCommand wrong(q);Json group;
        log->begin();
        expect("mismatched confirmation rejected",resumeSelector(q,wrong,*log,0,2,group),0);
    });
    scenario("selection enumeration",[&]{
        auto row=decision();Position p(row);
        std::array<int,64> seen{};
        auto count=[&](const Core& next,const BindLog& log){
            if(next.unsup||log.overflow||log.n_selects!=2)throw Error("incomplete double activation");
            int key=0;
            for(int i=0;i<2;++i){
                const auto& group=log.selects[i];
                if(group.effect!=p.db.id(effect)||group.n_cand!=3||group.n_picked<0||group.n_picked>2)
                    throw Error("invalid activation bounds");
                int mask=0;
                for(int j=0;j<group.n_picked;++j){
                    const auto& ref=group.picked[j];
                    if(ref.g||ref.n<31||ref.n>33||(mask&(1<<(ref.n-31))))throw Error("invalid choice");
                    mask|=1<<(ref.n-31);
                }
                key=key*8+mask;
            }
            ++seen.at(key);
        };
        auto active=[] {return true;};
        expect("all combinations visited",visitSelections(*p.core,0,0,64,active,count),1);
        for(int a=0;a<7;++a)for(int b=0;b<7;++b)selectionPairs+=seen[a*8+b]==1;
        expect("zero, one and two cards per activation",selectionPairs,49);
        int calls=0;
        auto tick=[&](const Core&,const BindLog&){++calls;};
        expect("limited run incomplete",visitSelections(*p.core,0,0,5,active,tick),0);
        expect("combination cap",calls,5);
        ++selectionLimits;
        calls=0;
        expect("cancelled run incomplete",visitSelections(*p.core,0,0,64,[&]{return calls<3;},tick),0);
        expect("stops on cancellation",calls,3);
        ++selectionLimits;
        calls=0;
        expect("skip has no choices",visitSelections(*p.core,2,0,64,active,tick),1);
        expect("no synthetic prompts on skip",calls,0);
        expect("root unchanged",p.core->g.st.turn==11&&p.core->g.st.play_count==0&&!p.core->blog,1);
    });
    scenario("selection best terminal score",[&]{
        auto row=decision();Position p(row);
        const Route pathToEnd{0x200,0x200,0x200,0x200};
        const Ids candidates{33,32,31},bestPair{33,32};
        Plan greedy;
        auto starter=finish(p,pathToEnd,greedy);
        // Independently replay every legal pair of subsets using the real
        // card effects, including two empty responses. Keep activation order.
        const std::array<Ids,7> options{{{},{33},{32},{31},{33,32},{33,31},{32,31}}};
        int checked=0,leaders=0;
        int64_t highest=-1;
        Plan winner;
        for(const auto& a:options)for(const auto& b:options){
            auto request=greedy;
            auto& picks=request.before.front().picks;
            picks.clear();
            for(const auto* group:{&a,&b}){
                picks.push_back({-1,int(group->size())});
                for(int id:*group)picks.push_back({id,0});
            }
            Plan trial;
            auto result=finish(p,pathToEnd,trial,&request);
            checkGroups(result,row,candidates,a,b);
            ++checked;
            const auto score=num(result,"score");
            if(score>highest){highest=score;leaders=0;winner=std::move(trial);}
            if(score==highest)++leaders;
        }
        expect("all legal pairs finish",checked,49);
        expect("unique best pair",leaders,1);
        expect("improves on greedy",highest>num(starter,"score"),1);
        expect("first enhanced draw",gain(winner,1),13);
        expect("second enhanced draw",gain(winner,2),13);
        Json best;
        Solve(row,2,false,0,[]{return true;},[&](Json r){best=std::move(r);});
        ++selectionSearches;
        selectionTrials=num(field(best,"detail"),"selectionTrials");
        expect("production search finished",str(best,"state")=="done",1);
        expect("all pairs tried",selectionTrials>=49,1);
        expect("production score equals exhaustive replay",num(best,"score",-1),highest);
        checkGroups(best,row,candidates,bestPair,bestPair);
        expect("search reports both activations",best.at("selectionGroups").size(),2);
        // The same two instances remain valid in reversed candidate order.
        // The second action must also track its card after the draw order flips.
        std::swap(row["deck"][0],row["deck"][1]);
        Position reversed(row);
        Plan retained;
        const auto again=finish(reversed,pathToEnd,retained,&winner);
        checkGroups(again,row,{32,33,31},bestPair,bestPair);
        expect("reordered candidates remain playable",num(again,"score"),highest);
    });
    scenario("selection T10 repeated pair",[&]{
        // A six-card audition. The drink appends G1/G2/G3 to the grave.
        // The first alpha draws the double-play card from the reshuffle,
        // leaving the eligible copies in deck order G1, G3, G2.
        auto scene=[&](bool consumed){
            auto row=data.at("tops").at(1);
            row.update(Json{{"turn",10},{"random",2000003638},{"examCardPlayCount",19},
                {"playableValueAddCount",2},{"block",40},{"currentParameterType",1},
                {"turnTargetStatusParameterTypeList",std::vector<int>(12,1)},
                {"hand",{1,2,3,4}},{"grave",{5,6}},{"deck",Json::array()},
                {"cards",Json::object()},{"drinkList",Json::array()},
                {"statusList",Json::array({Json{{"class","ParameterBuffStatusEffect"},{"turn",4}}})}});
            for(int n:{1,2,6})row["cards"][to_string(n)]={{"id","p_card-00-act-0_001"},{"up",0}};
            row["cards"]["3"]=copy;
            row["cards"]["4"]=completion;
            row["cards"]["5"]={{"id","p_card-01-men-3_006"},{"up",2}};
            if(!consumed)row["drinkList"].push_back(first);
            else for(int n:{31,32,33}){
                row["cards"][to_string(n)]=copy;
                row["grave"].push_back(n);
            }
            opening(row);
            return row;
        };
        const Route route{0,0x200,0x200,0x200,0x201,0x200,0x202,0x100,0x200,0x200,0x100};
        const Route tail(route.begin()+1,route.end());
        auto before=scene(false),after=scene(true);
        Position origin(before),live(after);
        Plan plan,fresh;
        const auto predicted=finish(origin,route,plan);
        const auto fallback=finish(live,tail,fresh);
        // Expose the same action as the current decision, while the three
        // copies still have simulation-local IDs. Card 1 also exists in the
        // original deck and must not collide with the first generated card.
        Position generatedView(before);
        for(int i=0;i<5;++i){
            auto c=generatedView.core.get();
            if(session_step(c,i?0:1,route[i]&255)||c->unsup)throw Error("T10 setup failed");
        }
        Plan generatedPlan;
        auto pending=finish(generatedView,Route(route.begin()+5,route.end()),generatedPlan);
        checkGroups(pending,before,{-1,-3,-2},{-3,-2},{-3,-2});
        expect("generated-instance continuation",num(pending,"score"),num(predicted,"score"));
        generated+=plan.before.at(1).generated;
        if(!plan.align(1,Checkpoint(*live.core)))throw Error("T10 post-drink alignment rejected");
        using Picks=std::vector<std::array<int,2>>;
        const Picks target{{-1,2},{33,0},{32,0},{-1,2},{33,0},{32,0}};
        const Picks greedy{{-1,2},{31,0},{32,0},{-1,2},{31,0},{32,0}};
        expect("two mapped groups",plan.before.at(5).picks==target,1);
        expect("fresh greedy picks change with real IDs",fresh.before.at(4).picks==greedy,1);
        expect("greedy changes the score",num(fallback,"score")!=num(predicted,"score"),1);
        Plan resumed;
        const auto kept=finish(live,tail,resumed,&plan,1);
        expect("both choices retained",resumed.before.at(4).picks==target,1);
        expect("inherited finish",num(kept,"score"),num(predicted,"score"));
        expect("first draw stayed unmodified",gain(resumed,5),1);
        expect("two enhancements applied",gain(resumed,7),13);
        expect("other selected card also doubled",gain(resumed,8),13);
        // The two activations are independent. A different valid second
        // group must change the actual growth, even with the same first group.
        auto split=plan;
        auto& groups=split.before.at(5).picks;
        groups.at(4)={31,0};
        Plan mixed;
        finish(live,tail,mixed,&split,1);
        expect("different second group retained",mixed.before.at(4).picks==groups,1);
        expect("first draw enhanced once",gain(mixed,5),7);
        expect("first group only",gain(mixed,7),7);
        expect("both groups",gain(mixed,8),13);
        for(int invalid:{99,32}){
            auto stale=plan;
            stale.before.at(5).picks.at(4)={invalid,0};
            ReplayFailure failure;
            string why;
            const auto rejected=replay(live,tail,false,nullptr,&stale,1,&why,&failure);
            const string prefix=invalid==99?"missing":"duplicate";
            expect(prefix+" second target rejected",rejected.is_null(),1);
            expect(prefix+" rejected at fifth action",failure.step,5);
            if(rejected.is_null())++rejections;
            Plan retry;
            auto retried=finish(live,tail,retry);
            expect(prefix+" fresh fallback",num(retried,"score"),num(fallback,"score"));
            expect(prefix+" no leaked choices",retry.before.at(4).picks==fresh.before.at(4).picks,1);
        }
    });
    return {{"scenarios",scenarios},{"assertions",tests.size()-start},{"replays",replays},
            {"selectionPairs",selectionPairs},{"selectionSearches",selectionSearches},
            {"selectionLimits",selectionLimits},{"selectionTrials",selectionTrials},
            {"rejections",rejections},{"generatedCards",generated},{"enrichedCards",enriched}};
}
} // namespace ExamMobile
