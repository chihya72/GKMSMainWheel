// Included inside ExamMobile. Validate external tables before any simulation.
static bool packDepth(int depth, Json::parse_event_t, Json&){
    if(depth>32)throw Error("求解包嵌套过深");
    return true;
}
static void requirePack(bool ok,const char* message="求解包内容无效"){
    if(!ok)throw Error(message);
}
static int bounded(const Json& j,const char* k,int lo,int hi,int fallback=-1){
    if(!j.contains(k)&&fallback>=0)return fallback;
    const auto& v=j.at(k);
    requirePack(v.is_number_integer()&&v>=lo&&v<=hi,"求解包参数超出范围");
    return v.get<int>();
}
static void keys(const Json& j,std::initializer_list<std::string_view> known){
    requirePack(j.is_object());
    for(auto it=j.begin();it!=j.end();++it)
        requirePack(std::find(known.begin(),known.end(),it.key())!=known.end(),"求解包需要新版本插件");
}
struct Method {
    int variant=3,levels=0,iterations=8,picks=4,ms=0,stabilize=1,repeat=0;
    static Method read(const Json& j,bool nested=false){
        keys(j,{"variant","levels","iterations","picks","ms","stabilize","repeat","ifBehind"});
        requirePack(!nested||!j.contains("ifBehind"));
        return {bounded(j,"variant",0,3,3),bounded(j,"levels",0,4,0),bounded(j,"iterations",1,32,8),
                bounded(j,"picks",0,7,4),bounded(j,"ms",0,3000,0),bounded(j,"stabilize",1,4,1),bounded(j,"repeat",0,32,0)};
    }
};
struct Strategy {
    string mode;
    int plan=0,status=0,effect=0,from=1,until=1000,retries=4;
    bool scoreOnly=false;
    struct Pass { Method normal,behind; };
    std::vector<Pass> passes;
    bool fits(const Json& r)const{
        return (mode.empty()||str(r,"mode")==mode)&&(!plan||num(r,"planType")==plan)&&
            (!status||num(r,"idolStatusType")==status)&&(!effect||num(r,"mainEffectType")==effect)&&
            num(r,"turn")>=from&&num(r,"turn")<=until;
    }
    static Strategy read(const Json& j){
        keys(j,{"mode","plan","status","effect","from","until","retries","scoreOnly","passes"});
        Strategy s;
        s.mode=str(j,"mode");
        const std::string_view names[]={"Tower","Lesson","Audition","LessonRefine","AuditionRefine","Seminar",
            "SeminarAudition","Angya","TourManual","TourAuto","Competition","*"};
        requirePack(std::find(std::begin(names),std::end(names),s.mode)!=std::end(names),"求解包模式不支持");
        if(s.mode=="*")s.mode.clear();
        s.plan=bounded(j,"plan",0,1000,0);s.status=bounded(j,"status",0,1000,0);
        s.effect=bounded(j,"effect",0,10000,0);s.from=bounded(j,"from",1,1000,1);
        s.until=bounded(j,"until",s.from,1000,1000);s.retries=bounded(j,"retries",0,12,4);
        s.scoreOnly=j.value("scoreOnly",false);
        const auto& list=j.at("passes");
        requirePack(list.is_array()&&!list.empty()&&list.size()<=8);
        for(const auto& item:list){
            auto m=Method::read(item);
            s.passes.push_back({m,item.contains("ifBehind")?Method::read(item.at("ifBehind"),true):m});
        }
        return s;
    }
};
static void validateMaster(const MasterDesc& m){
    auto range=[](int off,int n,int size){requirePack(n>=0&&off>=0&&n<=size&&off<=size-n,"求解包表引用越界");};
    auto sid=[&](int i){requirePack(i>=-1&&i<m.n_strings,"求解包字符串越界");};
    const int sizes[]={m.n_effects,m.n_triggers,m.n_enchants,m.n_searches,m.n_pools,m.n_drinks,m.n_grows,m.n_cards};
    for(int k=0;k<8;++k)for(int i=0;i<m.n_strings;++i){
        int v=m.by_sid[k*m.n_strings+i];
        requirePack(v>=-1&&v<sizes[k],"求解包索引无效");
    }
    auto sids=[&](int off,int n){
        range(off,n,m.n_pool32);
        for(int i=0;i<n;++i)sid(m.pool32[off+i]);
    };
    requirePack(m.n_cards>0&&m.n_triggers>0&&m.n_effects>0);
    range(m.panic_candidates_off,m.n_panic_candidates,m.n_pool64);
    for(int i=0;i<m.n_cards;++i){
        const auto& r=m.cards[i];sid(r.id);sid(r.play_trigger);sid(r.move_trigger);sid(r.status_enchant);
        range(r.link_off,r.n_link,m.n_links);sids(r.eg_off,r.n_eg);sids(r.mv_off,r.n_mv);
    }
    for(int i=0;i<m.n_links;++i){sid(m.links[i].effect);sid(m.links[i].trigger);}
    for(int i=0;i<m.n_effects;++i){
        const auto& e=m.effects[i];sid(e.id);sid(e.search);sid(e.enchant);sid(e.target_card);
        sid(e.chain);sid(e.chain2);sid(e.pick_ref);sids(e.grow_off,e.n_grow);
    }
    for(int i=0;i<m.n_triggers;++i){
        const auto& t=m.triggers[i];sid(t.id);sid(t.search);sids(t.fss_off,t.n_fss);
        range(t.phase_off,t.n_phase,m.n_pool64);range(t.pval_off,t.n_pval,m.n_pool64);
        range(t.fst_off,t.n_fst,m.n_pool64);range(t.fsv_off,t.n_fsv,m.n_pool64);
        range(t.fsc_off,t.n_fsc,m.n_pool64);range(t.etype_off,t.n_etype,m.n_pool64);
    }
    for(int i=0;i<m.n_searches;++i){
        const auto& r=m.searches[i];sid(r.id);sid(r.pool);
        sids(r.eg_off,r.n_eg);sids(r.card_off,r.n_card);
        range(r.cat_off,r.n_cat,m.n_pool64);range(r.rar_off,r.n_rar,m.n_pool64);range(r.upg_off,r.n_upg,m.n_pool64);
    }
    for(int i=0;i<m.n_pools;++i){
        const auto& r=m.pools[i];sid(r.id);requirePack(r.n_ent>=0&&r.n_ent<=m.n_pool64/3);
        range(r.ent_off,3*r.n_ent,m.n_pool64);
    }
    for(int i=0;i<m.n_enchants;++i){const auto& r=m.enchants[i];sid(r.id);sid(r.trigger);sids(r.eff_off,r.n_eff);}
    for(int i=0;i<m.n_card_enchants;++i){const auto& r=m.card_enchants[i];sid(r.id);sid(r.trigger);sids(r.grow_off,r.n_grow);}
    for(int i=0;i<m.n_drinks;++i){const auto& r=m.drinks[i];sid(r.id);sids(r.eff_off,r.n_eff);}
    for(int i=0;i<m.n_custs;++i){const auto& r=m.custs[i];sid(r.id);sid(r.card);sids(r.grow_off,r.n_grow);}
    for(int i=0;i<m.n_grows;++i){
        const auto& r=m.grows[i];sid(r.id);sid(r.play_effect);sid(r.status_enchant);sid(r.play_trigger);sid(r.play_effect_trigger);
        sids(r.tgt_off,r.n_tgt);sids(r.ttgt_off,r.n_ttgt);sids(r.eg_off,r.n_eg);
    }
}
