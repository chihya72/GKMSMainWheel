#pragma once

namespace ExamMobile {
// Synthetic Refine snapshots. Only the public card/trigger definitions and
// the observed turn boundaries are needed. Filler cards have no side effects.
inline Json CheckEncore(const Json& data,Json& tests){
    const string memory="p_card-01-ido-3_202",alpha="p_card-01-ref-1_099";
    const string enchant="enchant-"+memory+"-enc02";
    const string trigger="e_trigger-exam_turn_interval-2-stamina_up_multiple-800";
    const string force="e_effect-exam_force_play_card_search-p_card_search-target_is_self-exam_status_enchant_encore-all-1_1";
    const string mission="e_trigger-refine_plan1-exam_mission-";
    using Hits=std::array<int,3>;
    const auto before=tests.size();
    int scenarios=0,checkpoints=0,automatic=0,alphas=0,missionChecks=0;
    string label;
    auto expect=[&](const string& name,int64_t actual,int64_t expected,
                    const string& table="",const string& id=""){
        Json test{{"case","TOPS encore "+label+" "+name},{"actual",actual},
                  {"expected",expected},{"ok",actual==expected}};
        if(!table.empty()){test["table"]=table;test["id"]=id;}
        tests.push_back(std::move(test));
    };
    auto scenario=[&](const string& name,auto run){
        label=name;++scenarios;
        try{run();}
        catch(const std::exception& e){
            tests.push_back({{"case","TOPS encore "+name},{"error",e.what()},{"ok",false}});
        }
    };
    auto rowFor=[&](bool course,int turn,int hp,int played,int thisTurn,int focus,
                    Hits hits,int charges,int phaseCount){
        Json row=data.at("tops").at(course?0:1);
        row.update(Json{{"turn",turn},{"limitTurn",course?10:12},{"stamina",hp},{"maxStamina",33},
            {"judgeParameter",0},{"block",40},{"examCardPlayCount",played},{"turnCardPlayCount",thisTurn},
            {"hand",{2,3,4}},{"lost",{1}},{"deck",Json::array()},{"cards",Json::object()},
            {"statusList",Json::array()},{"refineMissions",Json::array()}});
        if(course){
            row["limitBorder"]=200;row["clearBorder"]=100;
            row["turnTargetStatusParameterTypeList"]=std::vector<int>(10,1);
        }else{
            row["refineSectionNumber"]=1;
            row["currentParameterType"]=row.at("turnTargetStatusParameterTypeList").at(turn-1);
            row["auditionNpcDataList"]=Json::array({Json{{"currentScore",0},
                {"scoreList",{0,0,0,0,0,0,0,0,0,0,0,2499}}}});
        }
        row["cards"]["1"]={{"id",memory},{"up",1}};
        for(int i=2;i<=20;++i){
            row["cards"][to_string(i)]={{"id","p_card-00-act-0_001"},{"up",0}};
            if(i>=5)row["deck"].push_back(i);
        }
        auto& statuses=row["statusList"];
        if(focus)statuses.push_back({{"class","LessonBuffStatusEffect"},{"value",focus}});
        const char* ids[2][3]={{"080","067","035"},{"028","079","054"}};
        for(int i=0;i<3;++i){
            auto key=mission+ids[course][i];
            statuses.push_back({{"class","TriggerMissionStatusEffect"},{"triggerId",key},{"achieveCount",hits[i]}});
            row["refineMissions"].push_back({{"number",i+1},{"produceExamTriggerId",key},
                {"quantity",i==2?2:1},{"resourceType",14},{"thresholdTriggerCount",1}});
        }
        // IsTurnIntervalTrigger uses get_TurnCount. The captured phase counter
        // can stop while stamina is low, even as turnCount continues to grow.
        if(charges)statuses.push_back({{"class","TriggerEffectStatusEffect"},{"isEncoreEnchant",true},
            {"triggerCardId",memory},{"statusEnchantId",enchant},{"triggerId",trigger},
            {"triggerPhaseTypes",{22}},{"triggerPhaseValues",{2}},{"turnCount",turn-1},
            {"phaseCounts",{{"22",phaseCount}}},{"phaseCount",phaseCount},
            {"isCountLimited",true},{"count",charges},{"isCountInTurnLimited",true},
            {"limitCountInTurn",1},{"limitCountInTurnRemain",thisTurn&&turn==5?0:1}});
        return row;
    };
    auto setAlpha=[&](Json& row,int number){
        row["cards"][to_string(number)]={{"id",alpha},{"up",0},{"isEndTurnLost",true}};
    };
    auto prepare=[](Json& row){
        row["currentTurnHandCardList"]=Json::array();
        for(auto& n:row.at("hand")){
            const auto& card=row.at("cards").at(n.dump());
            row["currentTurnHandCardList"].push_back({{"id",card.at("id")},{"upgradeCount",card.at("up")}});
        }
    };
    auto missions=[&](const Position& p,const string& step,Hits hits){
        const auto& st=p.core->g.st;
        if(st.n_missions!=3||p.tops.partial)throw Error("missing Refine mission at "+step);
        for(int i=0;i<3;++i){
            const auto& key=p.db.label(st.mission_trigger[i]);
            expect(step+" "+key,st.mission_hits[i],hits[i],"triggers",key);
            ++missionChecks;
        }
        expect(step+" reward",p.tops.reward(st),int(hits[0]>0)+int(hits[1]>0)+2*int(hits[2]>0));
    };
    auto installed=[&](const Position& p,int origin,int remaining){
        const auto& st=p.core->g.st;
        int found=0;
        for(int i=0;i<st.n_tes;++i){
            const auto& t=st.tes[i];
            if(t.enchant_id!=p.db.id(enchant))continue;
            ++found;
            expect("turn "+to_string(st.turn)+" owner",t.owner_card,p.slots.at(1),"enchants",enchant);
            expect("turn "+to_string(st.turn)+" interval origin",t.interval22_origin,origin,"triggers",trigger);
            expect("turn "+to_string(st.turn)+" remaining",t.limit_count-t.spent_total,remaining,"enchants",enchant);
        }
        expect("turn "+to_string(st.turn)+" single installation",found,1);
        ++checkpoints;
    };
    auto step=[&](Position& p,int number,int nextTurn,int plays,int forced){
        auto c=p.core.get();
        const int index=number?zfind(c,Z_HAND,p.slots.at(number)):0;
        const auto old=c->g.st.play_count;
        const string name="T"+to_string(c->g.st.turn)+(number?" play "+to_string(number):" skip");
        if(index<0||session_step(c,number?0:2,index)||c->unsup)throw Error(name+" failed");
        const auto& st=c->g.st;
        expect(name+" turn",st.turn,nextTurn);
        expect(name+" total plays",st.play_count,plays);
        const int extra=int(st.play_count-old)-(number?1:0);
        expect(name+" automatic plays",extra,forced,"triggers",trigger);
        if(forced){
            expect(name+" automatically drawn hand",zlen(c,Z_HAND),4,"effects",force);
            expect(name+" forced card returned to lost",zfind(c,Z_LOST,p.slots.at(1))>=0,1);
            expect(name+" opening play count",st.turn_play_count,1);
            if(extra==1)++automatic;
        }
    };
    auto playAlpha=[&](Position& p,int number,int nextDraw,int plays){
        auto c=p.core.get();
        auto focus=c->g.st.lesson_buff;
        auto score=c->g.st.score;
        int size=zlen(c,Z_HAND);
        step(p,number,int(c->g.st.turn),plays,0);
        const string name="alpha "+to_string(number);
        expect(name+" moved to lost",zfind(c,Z_LOST,p.slots.at(number))>=0,1,"cards",alpha+"/0");
        expect(name+" replaces itself",zlen(c,Z_HAND),size);
        expect(name+" next draw",zfind(c,Z_HAND,p.slots.at(nextDraw))>=0,1,"effects","e_effect-exam_card_draw-0001");
        expect(name+" can continue",c->g.st.playable>0,1,"effects","e_effect-exam_playable_value_add-01");
        expect(name+" focus",c->g.st.lesson_buff,focus+1,"effects","e_effect-exam_lesson_buff-0001");
        expect(name+" score",c->g.st.score>score,1,"effects","e_effect-exam_lesson-0001-01");
        ++alphas;
    };

    scenario("course manual installation",[&]{
        auto row=rowFor(true,1,33,0,0,0,{0,0,0},0,0);
        row["hand"]={1,3,4};row["lost"]=Json::array();row["cards"].erase("2");
        prepare(row);Position p(row);
        step(p,1,2,1,0);
        expect("manual card consumed",zfind(p.core.get(),Z_LOST,p.slots.at(1))>=0,1,"cards",memory+"/1");
        installed(p,1,2);
        step(p,0,3,2,1);
        installed(p,1,1);
        missions(p,"T3 before manual play",{0,0,0});
        step(p,9,4,3,0);
        missions(p,"T3 automatic plus manual",{1,0,0});
    });
    scenario("course low stamina",[&]{
        auto row=rowFor(true,4,26,5,0,10,{1,0,0},1,2);
        prepare(row);Position p(row);
        installed(p,1,1);
        step(p,2,5,6,0);
        missions(p,"below focus threshold",{1,0,0});
        installed(p,1,1);
    });
    scenario("course eighth play",[&]{
        auto row=rowFor(true,6,26,7,0,12,{1,1,0},1,2);
        prepare(row);Position p(row);
        step(p,2,7,8,0);
        missions(p,"eighth play below encore threshold",{1,2,1});
        step(p,0,8,8,0);
        missions(p,"last qualifying turn",{1,3,1});
        step(p,0,9,8,0);
        missions(p,"after turn seven",{1,3,1});
    });
    scenario("audition consecutive turns",[&]{
        auto row=rowFor(false,2,25,7,3,11,{0,0,1},2,0);
        setAlpha(row,3);setAlpha(row,6);
        prepare(row);Position p(row);
        installed(p,1,2);
        playAlpha(p,3,5,8);
        missions(p,"T2 before end",{0,0,1});
        step(p,0,3,8,0);
        missions(p,"T2 four plays",{1,0,2});
        playAlpha(p,6,9,9);
        missions(p,"ninth play",{1,0,2});
        step(p,7,4,10,0);
        missions(p,"tenth play",{2,1,2});
    });
    // The first eligible turn was missed at 25/33. At T4 stamina
    // recovered, so T5 and T7 must fire even after restoring a snapshot.
    scenario("audition recovered",[&]{
        auto row=rowFor(false,4,27,11,1,12,{2,1,2},2,0);
        prepare(row);Position p(row);
        installed(p,1,2);
        step(p,2,5,13,1);
        installed(p,1,1);
        missions(p,"T5 first encore",{3,1,2});
        step(p,6,6,14,0);
        missions(p,"T6 no early repeat",{4,1,2});
        step(p,0,7,15,1);
        missions(p,"T7 second encore",{5,1,2});
        step(p,0,8,15,0);
        step(p,0,9,15,0);
        missions(p,"T9 charges exhausted",{6,1,2});
    });
    scenario("audition after first encore",[&]{
        auto row=rowFor(false,5,27,13,1,14,{3,1,2},1,1);
        prepare(row);Position p(row);
        installed(p,1,1);
        step(p,2,6,14,0);
        missions(p,"restored T6",{4,1,2});
        step(p,0,7,15,1);
    });
    scenario("audition after missed interval",[&]{
        auto row=rowFor(false,6,33,15,1,16,{4,1,2},1,1);
        setAlpha(row,5);setAlpha(row,6);
        prepare(row);Position p(row);
        installed(p,1,1);
        step(p,2,7,17,1);
        missions(p,"T7 after automatic play",{5,1,2});
        playAlpha(p,5,9,18);
        playAlpha(p,6,10,19);
        missions(p,"T7 before twentieth play",{5,1,2});
        step(p,7,8,20,0);
        missions(p,"T7 three manual plus one automatic",{6,2,3});
    });
    for(int hp:{23,24})scenario("audition T3 "+to_string(hp)+"/30",[&]{
        auto row=rowFor(false,2,hp,9,0,12,{0,0,1},2,0);
        row["maxStamina"]=30;
        prepare(row);Position p(row);
        const int fire=hp==24;
        step(p,0,3,9+fire,fire);
        missions(p,"automatic tenth play",{1,fire,1});
    });
    scenario("full route and restored suffixes",[&]{
        // Four manual actions on T2, then two each on T3 and T4. The last
        // card on T4 pays 4 HP and recovers ceil(33 * 0.20) before the
        // interval check. A skipped encore desynchronizes the next decision.
        auto snapshot=[&](int turn){
            const int played=turn==2?4:turn==3?8:10;
            auto row=rowFor(false,turn,24,played,0,10+turn,
                            {turn-2,int(turn==4),turn==2?1:2},2,0);
            for(int n:{3,7,11})setAlpha(row,n);
            row["cards"]["10"]={{"id","p_card-01-ido-3_215"},{"up",1}};
            if(turn==2)row["playableValueAddCount"]=2;
            else{
                if(turn==3){
                    row["hand"]={6,7,8};row["lost"]={1,3};row["grave"]={2,4,5};
                }else{
                    row["hand"]={10,11,12};row["lost"]={1,3,7};row["grave"]={2,4,5,6,8,9};
                }
                row["deck"]=Json::array();
                for(int i=turn==3?9:13;i<=20;++i)row["deck"].push_back(i);
            }
            prepare(row);return row;
        };
        const Route path{0x201,0x200,0x200,0x200,0x201,0x200,0x201,0x200,
                         0x200,0x100,0x100,0x100,0x100,0x100,0x100,0x100};
        auto start=snapshot(2);
        Position original(start);
        Plan plan;
        const auto finish=replay(original,path,false,&plan);
        if(!finish.is_object())throw Error("full audition replay failed");
        expect("T5 recovery",plan.before.at(8).hp,27,"effects","e_effect-exam_stamina_recover_multiple-0200");
        expect("T5 first encore",plan.before.at(8).played,13);
        expect("T6 no encore",plan.before.at(9).played,14);
        expect("T7 second encore",plan.before.at(10).played,15);
        for(int turn:{2,3,4}){
            const string prefix="restore T"+to_string(turn);
            const size_t offset=turn==2?0:turn==3?4:6;
            const auto& point=plan.before.at(offset);
            auto row=snapshot(turn);
            row["judgeParameter"]=point.score;row["block"]=point.block;
            Position resumed(row);
            expect(prefix+" alignment",plan.align(offset,Checkpoint(*resumed.core)),1);
            const Route tail(path.begin()+offset,path.end());
            auto result=replay(resumed,tail,false,nullptr,&plan,offset);
            expect(prefix+" score",num(result,"score",-1),num(finish,"score"));
            expect(prefix+" rewards",num(field(result,"tops"),"reward",-1),4);
            ++checkpoints;
            // A stale plan missing the automatic play must still be rejected
            // at the original failure offsets, even with a matching hand.
            Plan stale=plan;
            --stale.before.at(8).played;
            ReplayFailure failure;
            string why;
            result=replay(resumed,tail,false,nullptr,&stale,offset,&why,&failure);
            expect(prefix+" rejects stale route",result.is_null()&&why=="turn",1);
            expect(prefix+" failure step",failure.step,turn==2?9:turn==3?5:3);
        }
    });
    return {{"assertions",tests.size()-before},{"checkpoints",checkpoints},{"automaticPlays",automatic},
            {"alphaPlays",alphas},{"missionChecks",missionChecks},{"scenarios",scenarios}};
}
} // namespace ExamMobile
