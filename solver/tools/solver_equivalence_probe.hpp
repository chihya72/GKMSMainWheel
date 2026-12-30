#pragma once
namespace ExamMobile {
// Restore an actual second-copy play, not a renamed display string. Each
// negative control keeps the two names equal and changes one game field.
inline Json CheckEquivalence(const Json& data,Json& tests){
    const auto start=tests.size();
    int scenarios=0;
    auto expect=[&](const string& name,int64_t actual,int64_t wanted){
        tests.push_back({{"case","Copy equivalence "+name},{"actual",actual},
                         {"expected",wanted},{"ok",actual==wanted}});
    };
    auto scenario=[&](const string& name,auto run){
        ++scenarios;
        try{run();}
        catch(const std::exception& e){
            tests.push_back({{"case","Copy equivalence "+name},{"error",e.what()},{"ok",false}});
        }
    };
    const string id="p_card-01-ref-1_099";
    const string boost="g_effect-lesson_buff_add-3";
    auto hand=[&](int copies,bool grown){
        Json row=data.at("tops").at(1);
        row.update(Json{{"turn",12},{"currentParameterType",3},{"stamina",33},{"maxStamina",33},
            {"block",20},{"judgeParameter",0},{"examCardPlayCount",10},{"turnCardPlayCount",0},
            {"hand",Json::array()},{"cards",Json::object()},{"deck",Json::array()},
            {"drinkList",Json::array()},{"currentTurnHandCardList",Json::array()}});
        for(int i=1;i<=copies+5;++i){
            string key=i<=copies?id:"p_card-00-act-0_001";
            auto& card=row["cards"][to_string(i)];
            card={{"id",key},{"up",0},{"name","same label"},{"isEndTurnLost",i<=copies}};
            if(grown&&i<=copies)card["affectGrowEffectIdList"]={boost};
            if(i<=copies+1){
                row["hand"].push_back(i);
                row["currentTurnHandCardList"].push_back({{"id",key},{"upgradeCount",0}});
            }else row["deck"].push_back(i);
        }
        return row;
    };
    auto played=[&](Json row,int number,bool grown){
        auto& h=row.at("hand");
        h.erase(h.begin()+number-1);
        h.push_back(row.at("deck").front());
        row["deck"].erase(row["deck"].begin());
        row["lost"].push_back(number);
        row["lastLoggedCardInstance"]=number;
        row["turnCardPlayCount"]=1;row["examCardPlayCount"]=11;
        row["statusList"]=Json::array({Json{{"class","LessonBuffStatusEffect"},{"value",grown?4:1}}});
        row["judgeParameter"]=row["judgeParameterVisual"]=2;
        row["block"]=16;
        return row;
    };
    for(int copies:{2,3})for(bool grown:{false,true})scenario("manual swap",[&]{
        auto row=hand(copies,grown);
        Position origin(row);
        const Route path(copies+1,512);
        Plan plan;
        const auto prior=replay(origin,path,false,&plan);
        if(!prior.is_object())throw Error("initial route");
        expect("all alternate copies",plan.equivalentFirst.size(),copies-1);
        for(int actual=2;actual<=copies;++actual){
            auto after=played(row,actual,grown);
            // Use the same score/HP calculation as the live transition; only
            // which equal instance left the hand differs.
            auto core=std::make_unique<Core>(*origin.core);
            if(session_step(core.get(),0,actual-1)!=0)throw Error("manual move");
            auto& st=core->g.st;
            after["stamina"]=st.stamina;after["block"]=st.block;
            after["judgeParameter"]=after["judgeParameterVisual"]=st.score;
            after["statusList"][0]["value"]=st.lesson_buff;
            Position live(after);
            for(bool observed:{true,false}){
                auto aligned=plan;
                if(!aligned.align(1,Checkpoint(*live.core),observed?actual:-1))throw Error("swap not recognized");
                expect("correct actual copy",aligned.substituted,actual);
                Plan restored;
                auto result=replay(live,Route(path.begin()+1,path.end()),false,&restored,&aligned,1);
                expect("complete suffix",result.is_object(),1);
                expect("same result",num(result,"score",-1),num(prior,"score"));
                expect("same HP",num(result,"hp",-1),num(prior,"hp"));
                expect("live slot",restored.firstCard,actual==2?1:2);
            }
            auto invalid=plan;
            expect("unrelated instance",invalid.align(1,Checkpoint(*live.core),copies+1),0);
            auto changed=after;
            changed["cards"]["1"]["affectGrowEffectIdList"]={"g_effect-cost_reduce-2"};
            Position altered(changed);
            auto stale=plan;
            expect("changed survivor",stale.align(1,Checkpoint(*altered.core),actual),0);
        }
    });
    auto reject=[&](const string& name,auto change){
        scenario(name,[&]{
            auto row=hand(2,false);
            change(row);
            Position p(row);
            int32_t actions[32]{};
            int n=legal_actions(p.core.get(),actions);
            auto alternates=interchangeableHand(p,0,actions,n);
            expect(name,alternates.empty(),1);
        });
    };
    reject("different growth",[&](Json& row){row["cards"]["2"]["affectGrowEffectIdList"]={boost};});
    reject("different cost",[](Json& row){row["cards"]["2"].update(
        Json{{"hasPanicStaminaFix",true},{"panicStaminaFix",2},{"panicStaminaUntilTurn",12}});});
    reject("different permanent upgrade",[](Json& row){row["cards"]["2"]["up"]=1;});
    reject("same level different upgrade source",[](Json& row){
        row["cards"]["1"]["up"]=1;row["cards"]["2"].update(Json{{"up",1},{"tmpUpgradeCount",1}});
    });
    reject("different customization",[](Json& row){row["cards"]["2"].update(
        Json{{"produceCardCustomizeIdList",{"p_card_custom-refine_plan1-002"}},{"customizeCountList",{1}}});});
    reject("different automatic removal",[](Json& row){row["cards"]["2"]["isEndTurnLost"]=false;});
    reject("different play count",[](Json& row){row["cards"]["2"]["playCount"]=1;});
    reject("same label different ID",[](Json& row){row["cards"]["2"]["id"]="p_card-00-act-0_001";});
    reject("unknown state",[](Json& row){row["cards"]["2"]["solverErrors"]={{"cardStatus","unavailable"}};});
    reject("bound trigger",[](Json& row){
        row["statusList"].push_back({{"class","TriggerEffectStatusEffect"},{"triggerCardNumber",2},
            {"statusEnchantId","enchant-p_card-01-ido-3_202-enc02"},{"turnCount",1}});
    });
    scenario("published result",[&]{
        auto row=hand(2,false);
        row["game"]=77020;row["seed"]=row["random"]=8051;
        Json original,output;int invalidations=0;
        goalMode=0;manualTarget=0;
        Solve(row,1,false,0,[]{return true;},[&](Json r){original=std::move(r);});
        int first=int(num(original,"firstCard"));
        if(first!=1&&first!=2)throw Error("expected an alpha opening");
        MarkShown(row,original);
        int actual=3-first;
        auto after=played(row,actual,false);
        Solve(after,1,false,0,[]{return true;},[&](Json r){
            invalidations+=str(r,"state")=="replanning";output=std::move(r);
        });
        expect("no transient replan",invalidations,0);
        expect("same full forecast",num(output,"score"),num(original,"score"));
        expect("inherited and validated",str(output,"source")=="inherited"&&str(output,"resume")=="replayed",1);
        expect("no false deviation",str(output,"deviation").empty()&&str(output,"replanReason").empty(),1);
        expect("substitution evidence",num(field(output,"detail"),"equivalentPlayedInstance"),actual);
    });
    return {{"scenarios",scenarios},{"assertions",tests.size()-start}};
}
} // namespace ExamMobile
