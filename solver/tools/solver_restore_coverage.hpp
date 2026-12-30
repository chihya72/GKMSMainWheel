#pragma once

namespace ExamMobile {
// Independent JSON observations for short, deterministic sessions. Build both
// snapshots before the first move. No Core, slot index or derived rule state
// from the uninterrupted run is an input to the restored one.
inline Json CheckRestoreCoverage(const Json& data,Json& tests){
    const auto before=tests.size();
    Json records=Json::array();
    int scenarios=0;
    enum { positive=1,negative=2,boundary=4 };
    enum { play=0,drink=1<<8,skip=2<<8 };
    using List=std::vector<int>;
    const string basic="p_card-00-act-0_001";
    const string zeroCost="e_trigger-refine_plan1-exam_mission-052";
    const string twoPlays="e_trigger-refine_plan1-exam_mission-028";
    const string twoDebuffs="e_trigger-exam_end_turn-debuff_count_up-2-remaining_turn-1-for_tower_stage26";
    auto opening=[](Json& row){
        row["currentTurnHandCardList"]=Json::array();
        for(const auto& n:row.at("hand")){
            const auto& card=row.at("cards").at(n.dump());
            row["currentTurnHandCardList"].push_back({{"id",card.at("id")},{"upgradeCount",card.at("up")}});
        }
    };
    auto step=[](Position& p,int action){
        auto c=p.core.get();
        int32_t legal[32]{};
        const auto n=legal_actions(c,legal);
        if(c->g.s_finished||std::find(legal,legal+n,action)==legal+n||
           session_step(c,action>>8,action&255)||c->unsup)
            throw Error("illegal or unsupported action "+to_string(action)+" on turn "+to_string(c->g.st.turn));
    };
    auto observe=[](const Position& p){
        const auto& g=p.core->g;
        const auto& s=g.st;
        Json zones=Json::array(),inventory=Json::array();
        for(int z:{Z_HAND,Z_DECK,Z_GRAVE,Z_LOST,Z_HOLD,Z_REMOVE}){
            auto& pile=zones.emplace_back(Json::array());
            for(int i=0;i<g.zone_n[z];++i)pile.push_back(g.cards[g.zone[z][i]].number.n);
        }
        for(int i=0;i<g.n_drinks;++i)inventory.push_back(p.db.label(g.drinks[i]));
        return Json{{"turn",s.turn},{"finished",bool(g.s_finished)},{"attribute",s.current_parameter_type},
            {"score",{s.score,s.score_vocal,s.score_dance,s.score_visual,s.current_turn_total_add_parameter}},
            {"hp",{s.stamina,s.block,s.consumed_stamina,s.turn_consumed_stamina,s.block_consumption_sum}},
            {"plays",{s.play_count,s.turn_play_count,s.playable}},{"rng",g.rng},
            {"focus",s.lesson_buff},{"bonus",s.parameter_buff_remaining},
            {"multipliers",{llround(s.lesson_parameter_multiple*1000),llround(s.lesson_parameter_multiple_down*1000)}},
            {"extraCost",s.stamina_consumption_add_fix},{"drinks",inventory},{"zones",zones},
            {"hits",List(s.mission_hits,s.mission_hits+s.n_missions)}};
    };
    auto timed=[](const string& type,int value,int turns,int uid){
        return Json{{"class",type+"StatusEffect"},{"value",value},{"turn",turns},{"uid",uid},
                    {"isTurnLimited",true},{"isPassingTurnStart",true}};
    };
    struct End {
        int score,hp,block,plays;
        List hits{};
        int stars=-1;
    };
    for(const string mode:{"Lesson","Audition","Tower","LessonRefine","AuditionRefine"}){
        const bool lesson=mode=="Lesson"||mode=="LessonRefine";
        const bool refine=mode=="LessonRefine"||mode=="AuditionRefine";
        const bool tower=mode=="Tower";
        // Common card 001 costs four and grants nine. Dance uses 1500 per
        // mille with upward rounding. Lessons have no attribute multiplier.
        auto dance=[&](int points){return lesson?points:(3*points+1)/2;};
        const int recovery=refine?0:2;
        auto base=[&]{
            Json row=data.at("tops").at(lesson?0:1);
            row.update(Json{{"mode",mode},{"settingId",refine?"p_exam_setting-refine_global":"p_exam_setting-1"},
                {"turn",1},{"limitTurn",2},{"currentParameterType",1},{"turnTargetStatusParameterTypeList",{1,2}},
                {"vocalBonusPermil",1000},{"danceBonusPermil",1500},{"visualBonusPermil",2000},
                {"seed",3179},{"random",3179},{"stamina",28},{"maxStamina",30},{"block",0},
                {"judgeParameter",0},{"judgeParameterVocal",0},{"judgeParameterDance",0},{"judgeParameterVisual",0},
                {"totalConsumeStamina",0},{"currentTurnTotalConsumeStamina",0},{"currentTurnTotalAddParameter",0},
                {"hasLimit",lesson},{"clearBorder",lesson?100:1},{"limitBorder",lesson?200:0},
                {"hand",{1,2,3}},{"deck",{4,5,6,7,8,9}},{"grave",Json::array()},{"cards",Json::object()},
                {"statusList",Json::array()},{"drinkList",Json::array()}});
            if(!lesson){
                row["isStaticNpcScore"]=true;
                row["auditionNpcDataList"]=Json::array({Json{{"currentScore",1}}});
            }
            if(refine)row["refineMissions"]=Json::array();
            else{row.erase("refineMissions");row.erase("refineSectionNumber");}
            for(int i=1;i<=9;++i)row["cards"][to_string(i)]={{"id",basic},{"up",0},{"playCount",0}};
            opening(row);
            return row;
        };
        auto next=[&](const Json& initial,bool played){
            auto row=initial;
            row.update(Json{{"turn",2},{"currentParameterType",2},{"hand",{4,5,6}},
                {"deck",{7,8,9}},{"grave",{1,2,3}},{"statusList",Json::array()}});
            if(played){
                row.update(Json{{"examCardPlayCount",1},{"judgeParameter",9},
                    {"judgeParameterVocal",lesson?0:9},{"lastPlayedCategory",1},
                    {"lastPlayedKnown",true},{"lastPlayedInstance",1}});
                row["cards"]["1"]["playCount"]=1;
            }else row["stamina"]=std::min<int64_t>(30,num(initial,"stamina")+recovery);
            opening(row);
            return row;
        };
        auto mission=[](Json& row,const string& id,int hits){
            const int n=int(row.at("refineMissions").size())+1;
            row["refineMissions"].push_back({{"number",n},{"produceExamTriggerId",id},
                {"thresholdTriggerCount",1},{"quantity",1},{"resourceType",14}});
            row["statusList"].push_back({{"class","TriggerMissionStatusEffect"},{"triggerId",id},{"achieveCount",hits}});
        };
        auto family=[&](const string& key,const string& summary,auto examples){
            const string id="restore."+mode+"."+key;
            int evidence=0,count=0;
            string failure;
            auto run=[&](const string& label,int flags,const Json& first,int action,const Json& middle,
                         const List& remaining,const End& want){
                ++scenarios;++count;
                bool ok=true;
                auto expect=[&](const string& name,const Json& actual,const Json& expected){
                    const bool pass=actual==expected;
                    tests.push_back({{"case",id+" "+label+" "+name},{"id",id},
                                     {"ok",pass},{"actual",actual},{"expected",expected}});
                    if(!pass&&failure.empty())failure=label+" "+name;
                    ok&=pass;
                };
                try{
                    Position continuousRun(first);
                    step(continuousRun,action);
                    Position restored(middle);
                    if(remaining.empty()||continuousRun.core->g.s_finished||restored.core->g.s_finished)
                        throw Error("missing live continuation");
                    expect("capture warnings",Json::array({continuousRun.warnings,restored.warnings}),
                           Json::array({Json::array(),Json::array()}));
                    const auto observed=observe(continuousRun);
                    expect("restored checkpoint",observe(restored),observed);
                    expect("expected hand",observed.at("zones").at(0),middle.at("hand"));
                    expect("expected deck",observed.at("zones").at(1),middle.at("deck"));
                    expect("expected RNG",observed.at("rng"),middle.at("random"));
                    int i=0;
                    for(int move:remaining){
                        step(continuousRun,move);
                        step(restored,move);
                        expect("continuation "+to_string(++i),observe(restored),observe(continuousRun));
                    }
                    const auto& g=restored.core->g;
                    const auto& st=g.st;
                    expect("settlement",Json::array({bool(g.s_finished),st.score,st.stamina,st.block,st.play_count}),
                           Json::array({true,want.score,want.hp,want.block,want.plays}));
                    if(!want.hits.empty()){
                        expect("task counts",List(st.mission_hits,st.mission_hits+st.n_missions),want.hits);
                        if(refine)expect("task rewards",restored.tops.reward(st),
                            std::count_if(want.hits.begin(),want.hits.end(),[](int n){return n>0;}));
                    }
                    if(want.stars>=0){
                        expect("tower condition supported",restored.tops.tower.active(),true);
                        expect("tower stars",restored.tops.tower.stars(st,restored.tops.mode.placement(st.score)),want.stars);
                    }
                }catch(const std::exception& e){expect("execution",e.what(),"completed");}
                if(ok)evidence|=flags;
            };
            examples(run);
            if(!count)throw Error("empty restoration family "+id);
            const string status=!failure.empty()?"failed":evidence==7?"verified":"executed";
            records.push_back({{"id",id},{"status",status},{"positive",bool(evidence&positive)},
                {"negative",bool(evidence&negative)},{"boundary",bool(evidence&boundary)},
                {"detail",failure.empty()?summary+"，"+to_string(count)+" 组":failure}});
        };
        family("block","主动出牌跨回合，元气抵扣与实际耗体",[&](auto run){
            for(int block:{0,3,4,5,8}){
                auto a=base();a["block"]=block;
                auto b=next(a,true);
                const int spent=std::max(0,4-block);
                b.update(Json{{"stamina",28-spent},{"block",std::max(0,block-4)},
                              {"totalConsumeStamina",spent},{"blockConsumptionSumCount",std::min(block,4)}});
                End end{9+dance(9),28-(8-block),0,2};
                if(refine){
                    mission(a,zeroCost,0);mission(b,zeroCost,block>=4);
                    end.hits={int(block>=4)+int(block>=8)};
                }
                run(to_string(block),block==4?boundary:block<4?negative:positive,a,play,b,{play},end);
            }
        });
        family("skip","跳过回合，体力上限、恢复限制与课程规则",[&](auto run){
            for(int hp:{27,28,29,30})for(bool restricted:{false,true}){
                auto a=base();a["stamina"]=hp;
                if(restricted)a["statusList"].push_back(timed("StaminaRecoverRestriction",0,1,1));
                auto b=next(a,false);
                const int after=std::min(30,hp+(restricted?0:recovery));
                b["stamina"]=after;
                run(to_string(hp)+(restricted?" blocked":" normal"),restricted?negative:hp==29?boundary:positive,
                    a,skip,b,{play},{dance(9),after-4,0,1});
            }
        });
        family("drink","分别使用首、中、末槽饮料，核对分数、元气、集中和剩余顺序",[&](auto run){
            for(int i=0;i<3;++i){
                auto a=base();
                for(const char* id:{"pdrink_00-1-001","pdrink_00-1-004","pdrink_01-1-003"})
                    a["drinkList"].push_back({{"id",id}});
                auto b=a;
                b["drinkList"].erase(b["drinkList"].begin()+i);
                if(i==0)b.update(Json{{"judgeParameter",10},{"judgeParameterVocal",lesson?0:10},
                                      {"currentTurnTotalAddParameter",10}});
                if(i==1)b.update(Json{{"block",7},{"currentTurnTotalBlock",7}});
                if(i==2)b["statusList"].push_back({{"class","LessonBuffStatusEffect"},{"value",3}});
                const int baseScore=i==2?12:9;
                run(to_string(i+1),i==0?positive:i==1?negative:boundary,a,drink+i,b,{play,play},
                    {(i==0?10:0)+baseScore+dance(baseScore),i==1?27:20,0,2});
            }
        });
        family("growth","抽到成长卡，分别核对费用减少、加分及叠加",[&](auto run){
            for(int flags=0;flags<4;++flags){
                auto a=base();
                auto& grows=a["cards"]["4"]["affectGrowEffectIdList"]=Json::array();
                if(flags&1)grows.push_back("g_effect-cost_reduce-2");
                if(flags&2)grows.push_back("g_effect-lesson_add-60");
                auto b=next(a,false);
                run(to_string(flags),!flags?negative:flags==3?boundary:positive,a,skip,b,{play},
                    {dance(flags&2?69:9),28+recovery-(flags&1?2:4),0,1});
            }
        });
        family("expiry","倍率、减益和额外费用在回合边界失效或保留，核对结算",[&](auto run){
            for(int mask=0;mask<8;++mask){
                auto a=base(),b=next(a,false);
                for(auto* row:{&a,&b}){
                    auto& statuses=(*row)["statusList"];
                    statuses.push_back({{"class","LessonBuffStatusEffect"},{"value",3}});
                    int bit=1;
                    for(const string kind:{"LessonParameterMultiple","LessonParameterMultipleDown","StaminaConsumptionAddFix"}){
                        const int turns=1+int((mask&bit)!=0)-int(row==&b);
                        if(turns)statuses.push_back(timed(kind,bit==4?2:500,turns,bit));
                        bit*=2;
                    }
                    if(tower){
                        auto& grades=(*row)["towerRanks"]=Json::array();
                        grades.push_back({{"rank",2},{"examBattleRank",1},{"triggers",Json::array()}});
                        grades.push_back({{"rank",3},{"examBattleRank",1},{"triggers",Json::array({
                            Json{{"id",twoDebuffs},{"count",1},{"achieveCount",0}}})}});
                    }
                }
                // 9 + 3 focus. Multipliers of 150% and 50% are independent.
                int points=mask&1?18:12;
                if(mask&2)points/=2;
                End end{dance(points),28+recovery-(mask&4?6:4),0,1};
                if(tower){
                    const int hit=(mask&6)==6;
                    end.hits={hit};end.stars=2+hit;
                }
                run(to_string(mask),mask==0?negative:mask==6?boundary:positive,a,skip,b,{play},end);
            }
        });
        family("midturn","同回合两次出牌，核对元气、已耗体力及任务进度",[&](auto run){
            for(int block:{0,4,5,6}){
                auto a=base();
                a.update(Json{{"turn",2},{"currentParameterType",2},{"deck",Json::array()},
                    {"block",block},{"playableValueAddCount",1},{"cards",Json::object()}});
                a["cards"]["1"]={{"id","p_card-00-act-0_002"},{"up",0}};
                a["cards"]["2"]={{"id",basic},{"up",0}};
                a["cards"]["3"]={{"id","p_card-00-men-0_003"},{"up",0}};
                opening(a);
                if(refine){mission(a,twoPlays,0);mission(a,zeroCost,0);}
                // Card 002 pays three, scores two and produces two block.
                auto b=a;
                const int spent=std::max(0,3-block),left=std::max(0,block-3)+2;
                b.update(Json{{"hand",{2,3}},{"grave",{1}},{"stamina",28-spent},{"block",left},
                    {"currentTurnTotalBlock",2},{"blockConsumptionSumCount",std::min(3,block)},
                    {"totalConsumeStamina",spent},{"currentTurnTotalConsumeStamina",spent},
                    {"judgeParameter",dance(2)},{"judgeParameterDance",lesson?0:dance(2)},
                    {"currentTurnTotalAddParameter",dance(2)},{"examCardPlayCount",1},{"turnCardPlayCount",1},
                    {"playableValueAddCount",0},{"lastPlayedInstance",1},{"lastPlayedCategory",1},{"lastPlayedKnown",true}});
                b["cards"]["1"]["playCount"]=1;
                End end{dance(2)+dance(9),28-spent-std::max(0,4-left),std::max(0,left-4),2};
                if(refine)end.hits={1,int(block>=5)};
                run(to_string(block),block==5?boundary:block<5?negative:positive,a,play,b,{play},end);
            }
        });
        family("refill","牌堆不足三张时洗回弃牌，核对随机状态和各牌区顺序",[&](auto run){
            for(int available:{0,1,2,3,6}){
                auto a=base();
                List deck,grave;
                for(int i=4;i<=9;++i)(i<4+available?deck:grave).push_back(i);
                a["deck"]=deck;a["grave"]=grave;
                auto b=next(a,false);
                grave.insert(grave.end(),{1,2,3});
                uint32_t rng=uint32_t(num(a,"random"));
                if(available<3){
                    // The observer uses the pre-step random state for each
                    // Fisher-Yates index. No engine shuffle routine is used.
                    for(size_t n=grave.size();n>1;--n){
                        const size_t index=(uint64_t(rng)*n)>>32;
                        std::swap(grave[index],grave[n-1]);
                        rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;
                    }
                    deck.insert(deck.end(),grave.begin(),grave.end());grave.clear();
                }
                b["hand"]=List(deck.begin(),deck.begin()+3);
                b["deck"]=List(deck.begin()+3,deck.end());b["grave"]=grave;b["random"]=rng;
                opening(b);
                run(to_string(available),available==3?boundary:available<3?positive:negative,
                    a,skip,b,{play},{dance(9),24+recovery,0,1});
            }
        });
    }
    if(records.empty()||!scenarios||tests.size()==before)throw Error("no restoration comparisons executed");
    return {{"scenarios",scenarios},{"assertions",tests.size()-before},{"records",std::move(records)}};
}
} // namespace ExamMobile
