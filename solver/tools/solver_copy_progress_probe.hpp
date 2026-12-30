#pragma once

namespace ExamMobile {
// iOS 3.7.3 deep-copies the holder's PhaseCountData before resetting the
// instance GUID and support upgrades. The card's unmodified lesson is 1 x 3.
inline Json CheckCopyProgress(const Json& data,Json& tests){
    const auto before=tests.size();
    const string id="e_effect-exam_card_duplicate-0001-p_card_search-hand-deck_last-select-0_1";
    const string holder="p_card-03-sup-3_250";
    const string trigger="e_trigger-exam_stance_change_count_interval-3";
    const string enchant="card_enchant-"+trigger+"-3-g_effect-lesson_add-10";
    int scenarios=0,copies=0;
    auto run=[&](string label,int direct,int phase,bool duplicate,bool generated=false){
        ++scenarios;
        label="Copy progress "+label+" ";
        auto expect=[&](const string& name,int64_t actual,int64_t expected){
            tests.push_back({{"case",label+name},{"table","effects"},{"id",id},
                {"actual",actual},{"expected",expected},{"ok",actual==expected}});
        };
        try{
            auto row=data.at("tops").at(1);
            row["mode"]="Tower";
            for(auto key:{"settingId","refineSectionNumber","auditionNpcDataList"})row.erase(key);
            row["planType"]=3;
            row["stanceChangeCount"]=row["directStanceChangeCount"]=direct;
            row["fullPowerPointGetSumCount"]=10;
            row["hand"]={1};
            row["deck"]={2};
            row["currentTurnHandCardList"]=Json::array({Json{{"id",holder},{"upgradeCount",0}}});
            Json status={{"id",enchant},{"produceExamTriggerId",trigger},{"triggerCount",3},{"spendCount",0}};
            if(phase>=0)status["phaseCounts"]={{"35",phase}};
            row["cards"]={{"1",{{"id",holder},{"up",0},{"cardStatus",status}}},
                          {"2",{{"id","p_card-00-act-0_001"},{"up",0}}}};
            Position p(row);
            auto* c=p.core.get();
            auto& g=c->g;
            int src=zget(c,Z_HAND,0),dst=-1;
            int progress=phase<0?2*direct:phase;
            auto change=[&](){
                const int next=g.st.idol_status_type==GK_STANCE_CONCENTRATION?
                    GK_STANCE_PRESERVATION:GK_STANCE_CONCENTRATION;
                if(!stance_change(c,next,1)||c->unsup)throw Error("direct stance change failed");
                progress+=2;
            };
            auto check=[&](int slot,const string& who){
                const int64_t actualPhase=card_stance_phase(c,slot,0);
                const auto& card=g.cards[slot];
                const auto* r=refresh_card(c,slot);
                const auto* lesson=r->n_play?eff_ptr(c,r->play[0].effect):nullptr;
                if(c->unsup||!lesson||lesson->type!=1)throw Error("missing lesson");
                // Interval 3, three activations at most, +10 to each lesson hit.
                const int fired=std::min(3,progress/6);
                expect(who+" phase",actualPhase,progress);
                expect(who+" fired",card.enchant_fired,fired);
                expect(who+" base total",(E_v1(lesson)+r->lesson_add)*(lesson->count+r->lesson_count_add),
                       (1+10*fired)*3);
            };
            if(generated){
                // Make another instance of the same ID mid-exam. Its initial
                // progress is independent of the first instance and global count.
                src=new_card(c,p.db.id(holder),0);
                if(src<0||c->unsup)throw Error("generation failed");
                zappend(c,Z_HAND,src);
                progress=0;
                check(src,"fresh");
                for(int i=0;i<3;++i)change();
            }
            check(src,"original");
            if(duplicate){
                const auto* effect=eff_ptr(c,p.db.id(id));
                if(!effect||effect->type!=30)throw Error("missing duplicate effect");
                auto& q=g.st.select_index_queue;
                q.n=1;q.len[0]=1;q.v[0][0]=zfind(c,Z_HAND,src);
                dst=g.n_cards;
                apply_effect(c,effect,1000);
                if(c->unsup||g.n_cards!=dst+1||zfind(c,Z_DECK,dst)<0)
                    throw Error("duplicate did not enter deck");
                ++copies;
                expect("copied card",g.cards[dst].produce_card_id,g.cards[src].produce_card_id);
                expect("generated identity",g.cards[dst].number.g,1);
                check(dst,"inherited");
            }
            for(int i=1;i<=5;++i){
                change();
                check(src,"source "+to_string(i));
                if(dst>=0)check(dst,"copy "+to_string(i));
            }
        }catch(const std::exception& ex){
            tests.push_back({{"case",label},{"table","effects"},{"id",id},{"ok",false},{"error",ex.what()}});
        }
    };
    run("baseline",0,0,false);
    run("fresh copy",0,0,true);
    run("regression phase 4 at direct 2",2,4,true);
    run("local zero at direct 2",2,0,true);
    run("legacy missing phase",2,-1,true);
    run("generated with growth",2,4,true,true);
    return {{"assertions",tests.size()-before},{"scenarios",scenarios},{"copies",copies}};
}
} // namespace ExamMobile
