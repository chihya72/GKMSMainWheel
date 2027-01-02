// Only compare settled decision boundaries in the same request. Use the actual
// bytes of the live state, not just its score, hand or a probabilistic digest.
// All positions share the same master, round and blocked pool. Skip unused
// storage using the simulator's own span layout, including sizes in the key.
static string decisionKey(const Core& c){
    CoreSpan spans[CORE_MAX_SPANS];
    const int count=core_tails<true>(&c,spans,1);
    const auto& g=c.g;
    const auto* base=reinterpret_cast<const char*>(&c);
    string key;
    auto put=[&](const auto& v){key.append(reinterpret_cast<const char*>(&v),sizeof(v));};
    int live=0;
    while(live<count&&spans[live].a<sizeof(g))++live;
    put(live);
    key.append(reinterpret_cast<const char*>(spans),sizeof(CoreSpan)*live);
    size_t pos=0;
    auto skip=[&](size_t left,size_t right){
        key.append(base+pos,left-pos);
        pos=right;
    };
    // Inactive slots can retain the previously removed drink or card.
    skip(offsetof(GkmsState,drinks)+sizeof(g.drinks[0])*core_clamp(g.n_drinks,8),offsetof(GkmsState,rng));
    int i=0;
    const auto limit=offsetof(GkmsState,zone);
    for(;i<live&&spans[i].a<limit;++i)skip(spans[i].a,spans[i].b);
    for(size_t z=0;z<7;++z){
        const auto begin=limit+z*sizeof(g.zone[0]);
        skip(begin+sizeof(g.zone[0][0])*core_clamp(g.zone_n[z],GKMS_MAX_CARDS),begin+sizeof(g.zone[0]));
    }
    for(;i<live;++i)skip(spans[i].a,spans[i].b);
    key.append(base+pos,sizeof(g)-pos);
    // Resolved card/trigger caches, temporary play scratch and log pointers
    // are not game state. Keep the non-portable decisions and draw counters.
    put(c.played_slots);put(c.reserved_drinks);put(c.missing_consumption_turn);
    put(c.lesson_step_type);put(c.battle_cap);put(c.force_turn_end);put(c.effect_draws);
    put(c.support_rolls_off);put(c.trigger_commands_enabled);put(c.sel_pick);
    put(c.predict);put(c.forecast_serial);put(c.tes_has_card);put(c.timer_has_card);
    put(c.end_timer_has_card);put(c.firing_timer_has_card);
    if(c.predict){put(c.tes_serial);put(c.timer_serial);put(c.end_timer_serial);}
    return key;
}

struct HybridStats {
    int beamNodes=0,beamLayers=0,beamCompletions=0,beamWins=0,mergedStates=0;
    int suffixSearches=0,suffixWins=0,endgamePruned=0;
    void describe(Json& out)const{
        out["beamNodes"]=beamNodes;out["beamLayers"]=beamLayers;
        out["beamCompletions"]=beamCompletions;out["beamWins"]=beamWins;
        out["mergedStates"]=mergedStates;out["endgamePruned"]=endgamePruned;
        out["suffixSearches"]=suffixSearches;out["suffixWins"]=suffixWins;
    }
};

// Rank partial routes in different ways. A setup action should not have
// to outscore a finisher on the very turn it is played. None of these
// heuristics is used to score a completed route.
struct BeamNode {
    Route path;
    std::array<double,6> rank{};
    void evaluate(const Core& child,const Position& p){
        const auto& s=child.g.st;
        const double actions=double(p.rd.limit_turn+s.extra_turns-s.turn)+s.playable;
        const double setup=double(s.lesson_buff+s.enthusiastic_buff+s.review)+s.parameter_buff_remaining;
        const double power=double(s.full_power_point+s.stance_change_count)+s.idol_status_step_count;
        const double resources=s.stamina+s.block*.5+child.g.n_drinks*3.;
        const auto value=p.tops.value(child);
        rank={double(s.score),setup,actions+zlen(&child,Z_HAND)*.1,
              power+double(s.n_tes),resources,-double(value.major)};
    }
};

static std::vector<BeamNode> retainDiverse(std::vector<BeamNode>& choices,size_t width){
    if(choices.size()<=width)return std::move(choices);
    std::vector<BeamNode> kept;
    kept.reserve(width);
    std::map<uint16_t,size_t> openings;
    // Rotate the leading criterion, then break ties by score and setup.
    // Relax the opening quota if there are few legal first actions.
    while(kept.size()<width){
        const size_t lane=kept.size()%choices.front().rank.size();
        BeamNode* best=nullptr;
        for(auto& node:choices){
            if(node.path.empty()||openings[node.path.front()]>=(width+1)/2)continue;
            if(!best||node.rank[lane]>best->rank[lane]||
               (node.rank[lane]==best->rank[lane]&&node.rank>best->rank))best=&node;
        }
        if(!best){openings.clear();continue;}
        ++openings[best->path.front()];
        kept.push_back(std::move(*best));
        best->path.clear();
    }
    return kept;
}

// Store paths, not a nearly megabyte-sized Core per node. One scratch pair
// suffices for the whole frontier. Rebuild the short prefix on demand.
template<class Ready,class Offer>
static void beamSearch(Position& p,bool keep,size_t width,HybridStats& stats,Ready ready,Offer offer){
    std::vector<BeamNode> layer(1);
    auto root=std::make_unique<Core>(),child=std::make_unique<Core>();
    for(int depth=0;depth<96&&!layer.empty()&&ready();++depth){
        std::vector<BeamNode> next;
        std::set<string> seen;
        size_t bytes=0;
        for(const auto& node:layer){
            if(!ready())return;
            core_copy(root.get(),p.core.get());
            int32_t actions[32]{};
            bool valid=true;
            for(auto a:node.path){
                legal_actions(root.get(),actions);
                const int kind=a>>8;
                if(session_step(root.get(),kind==2?0:kind==0?1:2,a&255)||root->unsup){valid=false;break;}
            }
            if(!valid)continue;
            const int count=legal_actions(root.get(),actions);
            for(int k=0;k<count;++k){
                if(!ready())return;
                const int kind=actions[k]>>8,index=actions[k]&255;
                if(keep&&kind==1)continue;
                ++stats.beamNodes;
                core_copy(child.get(),root.get());
                if(session_step(child.get(),kind,index)||child->unsup||child->g.st.select_index_queue.n)continue;
                auto path=node.path;
                path.push_back(acode(kind==0?2:kind==1?0:1,index));
                if(child->g.s_finished){
                    ++stats.beamCompletions;
                    offer(path,p.tops.value(*child));
                    continue;
                }
                if(bytes<4u*1024*1024){
                    auto key=decisionKey(*child);
                    const auto size=key.capacity();
                    if(!seen.insert(std::move(key)).second){++stats.mergedStates;continue;}
                    bytes+=size;
                }
                next.push_back({std::move(path)});
                next.back().evaluate(*child,p);
            }
        }
        layer=retainDiverse(next,width);
        ++stats.beamLayers;
    }
}
