// Included by MobileEngine.cpp. The selector can run before the first legal
// action. Resume the command that owns it, not the last Main-phase turn.
// A phase-6 dialog is inside a card or drink command. Reconstruct the
// complete action from its last settled state. Costs, repeats and automatic
// effects run once, regardless of the instant the presenter happened to bind.
static Json selectorRoot(const Json& modal){
    if(flag(modal,"tutorialRestricted")||flag(modal,"replay")||flag(modal,"forecast")||
       str(modal,"mode")=="Contest"||str(modal,"mode")=="Angya"||str(modal,"mode")=="TourAuto")
        throw Error("请按游戏提示操作");
    if(num(modal,"phase")!=6)return modal;
    const auto& before=field(modal,"selectorOrigin");
    if(!before.is_object()||num(before,"phase")!=6||flag(modal,"forecast")||flag(modal,"replay")||
       flag(before,"tutorialRestricted")||modal.contains("captureError")||num(modal,"selectorSerial")<=0)
        throw Error("未取得出牌前的局面");
    for(auto k:{"game","turn","mode","seed","session"})
        if(field(modal,k)!=field(before,k))throw Error("选牌局面已变化");
    const auto& answered=field(modal,"selectorAnswered");
    if((!answered.is_null()&&!answered.is_array())||answered.size()>=GK_BIND_SELECTS)
        throw Error("连续选牌记录不完整");
    const auto played=num(before,"examCardPlayCount",-1),now=num(modal,"examCardPlayCount",-1);
    if(played<0||now<played||now-played>int64_t(1+answered.size()))throw Error("出牌进度已变化");
    Json result=before;
    for(auto k:{"selectorCards","selectorRestricted","selectorPlayed","selectorDrinkId","selectorEffectId",
                "selectorCommandSource","selectorItemId","selectorEnchantUid",
                "selectorEffectType","selectorMovePositionType","selectorAnswered"})
        if(modal.contains(k))result[k]=modal.at(k);
    return result;
}
struct SelectorCommand {
    int phase=0,trigger=0,kind=-1,index=-1;
    std::vector<SelectionTrace::Fixed> confirmed;
    SelectionSequence sequence;
    int queued=-1;
    string source,item;
    std::vector<int> effects,ids,blocked;
    explicit SelectorCommand(const Position& p){
        const auto& row=p.row;
        phase=int(num(row,"phase"));
        if((phase<2||phase>7)||
           flag(row,"forecast")||flag(row,"replay")||str(row,"mode")=="Contest"||str(row,"mode")=="Unknown")
            throw Error("当前阶段无法独立选牌");
        auto* c=p.core.get();
        const auto& candidates=field(row,"selectorCards");
        if(!candidates.is_array()||candidates.empty()||candidates.size()>GK_BIND_CANDS)
            throw Error("候选牌未读全");
        for(const auto& n:candidates){
            if(!n.is_number_integer()||n<=0||n>INT32_MAX||!p.slots.count(n.get<int>()))
                throw Error("候选牌不在当前牌区");
            ids.push_back(n.get<int>());
        }
        std::sort(ids.begin(),ids.end());
        if(std::adjacent_find(ids.begin(),ids.end())!=ids.end())throw Error("候选牌编号重复");
        for(const auto& n:field(row,"selectorRestricted")){
            if(!n.is_number_integer()||n<=0||n>INT32_MAX||!std::binary_search(ids.begin(),ids.end(),n.get<int>()))
                throw Error("禁选牌与当前候选不符");
            blocked.push_back(n.get<int>());
        }
        item=str(row,"selectorItemId");
        const int64_t uid=num(row,"selectorEnchantUid",-1);
        const auto requested=str(row,"selectorEffectId");
        const int wanted=requested.empty()?-1:p.db.id(requested);
        if(!requested.empty()&&wanted<0)throw Error("未收录的选牌效果");
        if(phase==6){
            const auto drink=str(row,"selectorDrinkId");
            const auto played=num(row,"selectorPlayed",-1);
            if(!drink.empty()){
                kind=1;
                const int id=p.db.id(drink);
                for(int i=0;i<c->g.n_drinks;++i)if(c->g.drinks[i]==id){index=i;break;}
            }else if(played>0&&played<=INT32_MAX){
                kind=0;
                for(int i=0;i<zlen(c,Z_HAND);++i)
                    if(c->g.cards[zget(c,Z_HAND,i)].number.n==played){index=i;break;}
            }
            if(index<0)throw Error("无法确认本次出牌或饮料");
            source=action(p,*c,kind,index);
            for(const auto& answer:field(row,"selectorAnswered")){
                SelectionTrace::Fixed fixed{p.sid(answer,"effect"),{}};
                if(fixed.effect<0||!field(answer,"ids").is_array())throw Error("前次选牌未核实");
                for(const auto& v:answer.at("ids")){
                    if(!v.is_number_integer()||v<=0||v>INT32_MAX||
                       std::find(fixed.ids.begin(),fixed.ids.end(),v.get<int>())!=fixed.ids.end())
                        throw Error("前次选牌实例无效");
                    fixed.ids.push_back(v.get<int>());
                }
                confirmed.push_back(std::move(fixed));
            }
            sequence=item.empty()?SelectionSequence::action(c,kind,index):
                SelectionSequence::equipment(p,-1,wanted,item,uid);
            const int at=SelectionSequence::predecessor(c,sequence.effects,wanted);
            if(at>=0){
                queued=wanted;
                effects.push_back(sequence.effects[at]);
            }else effects.push_back(wanted);
            return;
        }
        // The command may supply only the enchant UID. Resolve its ordered
        // effects, including the refill following the optional opening discard.
        bool found=false,hasOwner=false;
        for(const auto& status:field(row,"statusList")){
            const auto owner=str(status,"triggerItemId");
            const auto observedUid=num(status,"uid",-1);
            if(uid>0&&observedUid!=uid)continue;
            if(!item.empty()&&item!=owner)continue;
            const auto* en=ench_row(c,p.sid(status,"statusEnchantId"));
            const auto* tr=trig_row(c,en?en->trigger:p.sid(status,"triggerId"));
            const auto& phases=field(status,"triggerPhaseTypes");
            const int type=tr&&tr->n_phase==1?int(P64(c,tr->phase_off)[0]):
                phases.size()==1&&phases[0].is_number_integer()?phases[0].get<int>():0;
            if((uid>0&&observedUid==uid)||(!item.empty()&&item==owner))hasOwner=true;
            if(wanted<0&&uid<=0&&item.empty()&&
                !((phase==3&&type==4)||(phase==4&&type==28)||(phase==2&&type==39)))continue;
            auto chain=SelectionSequence::statusEffects(p,status);
            // A queued refill after an optional discard is still part of
            // the same item. Resume at the pick, not at the refill.
            const int preceding=!item.empty()&&item==owner?
                SelectionSequence::predecessor(c,chain,wanted):-1;
            for(size_t j=0;j<chain.size();++j){
                const int id=chain[j];
                if(id<0||(wanted>=0&&wanted!=id&&preceding!=int(j)))continue;
                const auto* e=eff_ptr(c,id);
                if(!e||e->pick_range_type!=1)continue;
                if(found)throw Error("选牌来源不唯一");
                found=true;trigger=type;source=owner;
                if(preceding==int(j)){
                    queued=wanted;
                    sequence.item=owner;
                    sequence.uid=uid;
                    sequence.effects=chain;
                }
                effects.assign(chain.begin()+j,chain.end());
            }
        }
        if(!found){
            if(wanted<0||hasOwner)throw Error("未核实选牌来源");
            effects.push_back(wanted);
        }
        if(item.empty())item=source;
        if(!effects.empty()&&effects[0]>=0){
            auto* e=eff_ptr(c,effects.front());
            const auto* reported=queued>=0?eff_ptr(c,queued):e;
            const auto type=num(row,"selectorEffectType",-1),pos=num(row,"selectorMovePositionType",-1);
            if(!e||e->pick_range_type!=1||!reported||(type>0&&type!=reported->type)||(pos>0&&pos!=reported->move_pos))
                throw Error("选牌效果与主表不符");
        }
        source.clear();
        if(!item.empty())for(const auto& v:field(row,"itemList"))
            if(str(v,"id")==item){source=str(v,"name");break;}
        if(source.empty())source=phase<=3?"发牌前选牌":phase==7?"回合结束选牌":"回合开始选牌";
    }
};

static bool resumeSelector(Position& p,const SelectorCommand& cmd,SelectionTrace& trace,int low,int high,Json& group){
    auto* c=p.core.get();auto& s=c->g.st;
    c->blog=&trace;c->select_cb=&SelectionTrace::select;
    struct Unbind { Core* c;~Unbind(){c->blog=nullptr;c->select_cb=nullptr;} } clear{c};
    const int phase=cmd.phase;
    const auto bonus=parameter_permil(c);
    trace.confirmed=&cmd.confirmed;
    if(phase==6){
        // The player has already used this bottle. Finish its open command,
        // even on a manual deviation. Do not release any other reserved slot.
        if(cmd.kind==1)c->reserved_drinks&=~(1u<<cmd.index);
        if(session_step(c,cmd.kind,cmd.index)!=0)return false;
    }else{
        s._in_turn_start=phase<6;
        // Trigger charges have already been spent when the client queued the
        // command. Never replay SelectTriggers on the owner just to get its effect.
        ++c->indirect_depth;
        const int gate=gate_open(c,0);
        for(const int id:cmd.effects){
            const auto* e=id<0?nullptr:eff_ptr(c,id);
            if(!e)return false;
            apply_effect(c,e,bonus);
            if(c->unsup)return false;
        }
        gate_close(c,gate);--c->indirect_depth;
    }
    if(c->unsup||!trace.n_selects||trace.invalid||trace.overflow)return false;
    const auto at=cmd.confirmed.size();
    if(at>=size_t(trace.n_selects))return false;
    const auto& pick=trace.selects[at];
    if(phase==6){
        // Type and move position describe the observed queue head.
        // The pick's own ID and bounds are checked independently below.
        const auto* def=eff_ptr(c,cmd.queued>=0?cmd.queued:pick.effect);
        auto type=num(p.row,"selectorEffectType",-1),pos=num(p.row,"selectorMovePositionType",-1);
        if(!def||(type>0&&type!=def->type)||(pos>0&&pos!=def->move_pos))return false;
    }
    const auto hi=pick.pick_max?pick.pick_max:pick.pick_min;
    if((cmd.effects.front()>=0&&pick.effect!=cmd.effects.front())||size_t(pick.n_cand)!=cmd.ids.size()||
       std::min<int64_t>(pick.n_cand,pick.pick_min)!=low||low>high||high<1||
       (hi!=high&&std::min<int64_t>(pick.n_cand,hi)!=high))return false;
    std::vector<int> ids;
    for(int j=0;j<pick.n_cand;++j){
        if(pick.cand[j].g)return false;
        ids.push_back(pick.cand[j].n);
    }
    std::sort(ids.begin(),ids.end());
    if(ids!=cmd.ids)return false;
    for(int j=0;j<pick.n_picked;++j)
        if(std::find(cmd.blocked.begin(),cmd.blocked.end(),pick.picked[j].n)!=cmd.blocked.end())return false;
    Json groups=Json::array();
    selections(p,*c,trace,&groups);
    group=std::move(groups.at(at));
    if(cmd.queued>=0){
        cmd.sequence.annotate(p,group);
        if(!SelectionEffectMatches(p.row,group))return false;
    }
    if(phase==6)return trace.depth==trace.n_selects&&trace.depth>=trace.path.kept;
    if(phase<6&&s.n_force)drain_force_plays(c,1);
    if(!c->unsup)drain_moves_and_forced(c);
    if(c->unsup)return false;
    if(phase==2){
        apply_gimmick_rows(c,s.turn,0,bonus);
        if(!c->unsup)dispatch(c,4,0,0,bonus);
        if(!c->unsup&&s.n_force)drain_force_plays(c,1);
        if(c->unsup)return false;
    }
    if(phase<=3){
        session_deal_turn(c,s.turn==1,s.turn>1&&s.idol_status_type==GK_STANCE_FULL_POWER,nullptr);
    }else if(phase==4){
        session_after_deal(c,s.turn==1&&cmd.trigger!=28);
    }else if(phase==5){
        session_mark_start(c);
    }else{
        finish_turn_effects(c,0,bonus,1,0,0);
        if(c->unsup)return false;
        if(p.rd.has_score_cap&&!p.rd.final_audition&&s.score>=p.rd.score_cap)c->g.s_cleared=1;
        if(c->g.s_cleared||c->g.s_turn>=p.rd.limit_turn+s.extra_turns){
            c->g.s_finished=1;c->g.p_stamina=s.stamina;
        }else session_start_turn(c);
    }
    if(!c->unsup&&!c->g.s_finished&&s.has_score_limit&&s.score>=s.score_limit){
        c->g.s_cleared=1;session_end_turn(c,0);
    }
    return !c->unsup&&!trace.invalid&&!trace.overflow&&trace.depth==trace.n_selects&&trace.depth>=trace.path.kept;
}

// Never install a predicted score. Only offer a candidate path to the
// normal verifier, which replays it from the next real hand and RNG.
struct SelectorPlanSlot {
    std::mutex guard;
    std::weak_ptr<const Data> data;
    uint64_t revision=0;
    std::shared_ptr<Plan> plan;
};
static SelectorPlanSlot& selectorPlanSlot(){static SelectorPlanSlot slot;return slot;}
static std::shared_ptr<Plan> takeSelectorPlan(const Position& p){
    auto& slot=selectorPlanSlot();std::lock_guard lock(slot.guard);
    auto plan=std::move(slot.plan);
    if(slot.data.lock()==p.release&&slot.revision==p.conditions.revision&&plan&&plan->sameExam(p.row))return plan;
    return {};
}
static void SolveSelector(const Json& row,int low,int high,const std::function<bool()>& current,
                          const std::function<void(Json)>& send){
    if(!current())return;
    const auto restored=selectorRoot(row);
    Position p(restored);
    SelectorCommand cmd(p);
    if(!current())return;
    constexpr int goal=0,manual=0;
    const int64_t target=goal!=1?0:manual>0?manual:p.tops.mode.target();
    p.tops.configure(goal,target,manual>0);
    const bool keep=goal==2;
    if(cmd.kind==1){
        // A drink already in progress is the player's action. The constraint
        // still applies to every matching bottle left after this command.
        p.bottles.erase(p.bottles.begin()+cmd.index);
    }
    const int budget=std::clamp(preferredSeconds.load(),1,60);
    const double start=nowSec(),end=start+budget;
    const double collectUntil=start+std::min(.65,budget*.18);
    const auto warning=p.confidenceIssue();
    send(Json{{"pending",true},{"source",cmd.source},{"progress","正在比较"}});
    auto root=std::make_unique<Core>(*p.core);
    auto trace=std::make_unique<SelectionTrace>();
    struct Choice { SelectionTrace::Prefix prefix; RouteValue best; bool finished; };
    std::vector<Choice> choices;
    // A partial comparison is preferable to a frozen dialog. Budget the
    // prefix list by time and memory, retaining no candidate JSON per path.
    const int capacity=int((2u*1024u*1024u)/sizeof(Choice));
    int remaining=capacity;
    bool limited=false;
    do{
        if(!current())return;
        if(nowSec()>=collectUntil){limited=true;break;}
        core_copy(p.core.get(),root.get());trace->begin();
        Json group;
        if(resumeSelector(p,cmd,*trace,low,high,group)){
            auto prefix=trace->path;prefix.kept=trace->depth;
            choices.push_back({prefix,{},bool(p.core->g.s_finished)});
        }
    }while(trace->advance(--remaining));
    limited|=trace->truncated;
    if(choices.empty())throw Error("候选牌或操作与模拟不符");
    const auto& profile=p.db.profile(p.row);
    auto rules=std::make_unique<RuleTable>();
    if(keep){
        auto& r=rules->r[rules->n++];
        r.abs_mask=~uint64_t(0);r.mode=RT_FORBID;r.target=RT_T_DRINK;
    }
    const auto previous=activeRequest;
    struct Restore {const std::function<bool()>* old;~Restore(){activeRequest=old;}} restore{previous};
    activeRequest=&current;
    RouteValue best;
    Json winner,shown;
    // An already visible recommendation may have had much longer to search.
    // Treat it as a comparison floor only. Never import its score as a new
    // completion or pass its old continuation off as a replay of this dialog.
    const auto& baseline=field(row,"selectorBaseline");
    const auto& floor=field(baseline,"priorityKey");
    const bool compare=baseline.is_object();
    const bool comparable=compare&&field(baseline,"conditionRevision")==p.conditions.revision&&
        floor.is_array()&&floor.size()==3&&floor[0].is_number_integer()&&
        floor[1].is_number_integer()&&floor[2].is_number_integer()&&floor[1]>=0&&
        p.directLow==p.directHigh&&warning.empty();
    int checked=0,revisions=0,attempts=0;
    int64_t rollouts=0;
    std::shared_ptr<Plan> plan;
    auto consider=[&](size_t index,RouteValue v,Plan* next,const Json& group){
        auto& choice=choices[index];
        if(choice.best.score<0)++checked;
        if(choice.best.score<0||v.beats(choice.best))choice.best=v;
        // All candidates compete throughout the search, including after
        // publication. Only a fully replayed, strictly better plan can win.
        if(best.score>=0&&!v.beats(best))return;
        best=v;winner=group;
        plan=next?std::make_shared<Plan>(std::move(*next)):nullptr;
    };
    auto publish=[&](bool done){
        if(!current()||best.score<0||best.major>0)return;
        const Json priority={-best.major,best.score,best.minor};
        if(compare){
            if(!done)return;
            if(!comparable||!(priority>floor)){
                send(Json{{"retained",true},{"final",true},{"progress","保留原建议"}});
                return;
            }
        }
        auto& group=winner;
        const bool partial=!warning.empty()||limited||trace->truncated||checked<int(choices.size());
        const string progress=done?(partial?"部分试算":"已比较"):"比较中";
        if(!done&&(shown==group||checked<int(choices.size())))return;
        if(shown.is_object()&&shown!=group)++revisions;
        shown=group;
        {
            auto& slot=selectorPlanSlot();
            std::lock_guard lock(slot.guard);
            if(!current())return;
            slot.data=p.release;slot.revision=p.conditions.revision;slot.plan=plan;
        }
        send(Json{{"source",cmd.source},{"progress",progress},{"group",group},{"score",best.score},
                  {"priorityKey",priority},{"revision",revisions+1},{"final",done},
                  {"attempts",attempts},{"rollouts",rollouts},{"revisions",revisions},
                  {"note",warning},{"tested",checked},{"choices",choices.size()},{"limited",partial}});
    };
    // Rebuild each legal answer from the same settled position.
    std::vector<size_t> order;
    for(size_t i=0;i<choices.size();++i)order.push_back(i);
    auto attempt=std::make_unique<SelectionTrace>();
    for(int pass=0;current()&&nowSec()<end&&!order.empty();++pass){
        // Two equal sweeps. Then give the leaders longer trials, reserving
        // slots for challengers so an unlucky first seed never eliminates a pick.
        const size_t count=pass<2?order.size():std::min<size_t>(6,order.size());
        // On a short clock avoid spending nearly all remaining time on a
        // single seed after the first two sweeps.
        const double slice=std::min(pass==0?.008:pass==1?.018:std::min(.10,budget*.025),
                                    (end-nowSec())*.8/count);
        Method method;
        if(!profile.passes.empty())method=profile.passes[size_t(pass)%profile.passes.size()].normal;
        for(size_t j=0;j<count;++j){
            const auto index=order[pass>=2&&j>=4?4+(2*(pass-2)+j-4)%(order.size()-4):j];
            if(!current())return;
            if(nowSec()>=end)break;
            auto& choice=choices[index];
            ++attempts;
            core_copy(p.core.get(),root.get());
            attempt->begin();attempt->path=choice.prefix;
            Json group;
            if(!resumeSelector(p,cmd,*attempt,low,high,group))continue;
            if(p.core->g.s_finished){consider(index,p.tops.value(*p.core),nullptr,group);continue;}
            auto verify=[&](const Route& path,RouteValue value){
                if(!current()||path.empty()||value.score<0||
                   (choice.best.score>=0&&!value.beats(choice.best)))return;
                Plan candidate;
                const auto result=replay(p,path,keep,&candidate);
                if(!result.is_object()||num(result,"score")!=value.score)return;
                candidate.forecast=value.score;
                consider(index,candidate.quality,&candidate,group);
            };
            const double finish=std::min(end,nowSec()+slice);
            // After broad coverage, compare setup and scoring lines from the
            // actual post-pick hand. Charge this work to the same time slice.
            if(pass==2&&slice>.006){
                HybridStats stats;
                const auto until=std::min(finish,nowSec()+std::min(.018,slice*.4));
                beamSearch(p,keep,10,stats,[&]{return current()&&nowSec()<until;},verify);
            }
            if(!current())return;
            if(nowSec()>=finish)continue;
            SearchParams options{};
            options.variant=method.variant==3?(p.core->M==&p.db.refine?1:2):method.variant;
            options.seed=182+104729LL*(1+pass);
            options.transitions=-1;options.deadline=std::max(.0001,finish-nowSec());
            options.levels=method.levels?method.levels:2;
            options.iterations=method.iterations;options.stabilization=method.stabilize;
            options.repetition_limit=method.repeat;options.persist_policy=1;
            options.pick_variants=std::max(1,method.picks);
            PriorTable prior{};
            auto trial=std::make_unique<BatchResult>();auto search=std::make_unique<Search>();
            trial->tops=&p.tops;trial->openingTurn=p.core->g.st.turn;
            search->P=&options;search->res=&trial->result;search->root=p.core.get();search->prior=&prior;
            search->observe=BatchResult::observe;search->opening=BatchResult::opening;
            search->observer=trial.get();search->now=searchClock;search->started=nowSec();
            if(rules->n)search->rules=rules.get();
            policy_search_native(search.get());
            rollouts+=trial->result.rollouts;
            for(const auto& [key,bucket]:trial->moves)
                for(const auto& entry:bucket.best)verify(entry.path,entry);
        }
        if(!current())return;
        order.erase(std::remove_if(order.begin(),order.end(),[&](size_t i){return choices[i].finished;}),order.end());
        if(order.empty()||pass>=63||(pass>=3&&choices.size()==1))break;
        std::stable_sort(order.begin(),order.end(),[&](size_t x,size_t y){
            return choices[x].best.beats(choices[y].best);
        });
        // Show one provisional answer after coverage and one definitive
        // recommendation at the deadline. Never cycle cards mid-sweep.
        if(!shown.is_object())publish(false);
    }
    if(!current())return;
    if(best.score<0)throw Error("未找到可核验的完整路线");
    if(best.major>0)throw Error("未找到符合条件的选牌方案");
    publish(true);
}
