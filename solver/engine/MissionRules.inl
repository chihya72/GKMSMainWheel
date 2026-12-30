// Included in namespace ExamMobile after Data and RouteValue. Resolve each
// requirement once when loading the snapshot. Rollouts only compare integers.
static string requirement(const Data& db,const Core& c,const TriggerRow& tr){
    const auto* core=&c;
    if(trig_has_phase(core,&tr,23)&&tr.n_pval){
        auto interval=P64(core,tr.pval_off)[0];
        return "累计使用 "+to_string(interval)+" 张技能卡";
    }
    string text;
    int search=0;
    for(int j=0;j<tr.n_fst;++j){
        auto type=P64(core,tr.fst_off)[j];
        auto n=j<tr.n_fsv?P64(core,tr.fsv_off)[j]:0;
        bool neg=j<tr.n_fsc&&P64(core,tr.fsc_off)[j]==1;
        const auto value=to_string(n);
        string label;
        switch(type){
        case 22:label=(neg?"回合 ≤ ":"回合 > ")+value;break;
        case 33:label="集中";break;
        case 34:label="元气";break;
        case 35:label="好印象";break;
        case 38:label="好调回合";break;
        case 41:label=(neg?"剩余回合 > ":"剩余回合 ≤ ")+value;break;
        case 42:label="干劲";break;
        case 44:label="全力值";break;
        case 45:label="累计全力值";break;
        case 47:label="指针变更次数";break;
        case 51:{
            const auto id=db.label(predicate_search_id(core,&tr,j,search++));
            label=id=="p_card_search-ssr-lost"?"除外 SSR 卡数":
                  id=="p_card_search-lost-p_card-01-ref-1_099"?"除外适应力α数":"符合条件的卡数";
            break;
        }
        case 55:label="持续效果数";break;
        case 56:label="单回合使用技能卡";break;
        case 58:label="负面状态数";break;
        case 60:label="本回合消耗体力";break;
        case 61:label="歌唱得分";break;
        case 62:label="舞蹈得分";break;
        case 63:label="视觉得分";break;
        default:label="特殊条件";break;
        }
        if(type!=22&&type!=41&&label!="特殊条件")label+=(neg?" < ":" ≥ ")+value;
        if(!text.empty())text+=" · ";
        text+=label;
    }
    return text.empty()?"回合结束条件":text;
}

struct TowerGoals {
    struct Condition {
        int slot=-1,needed=0,current=-1;
        string text;
        int hits(const ExamStateP& st) const {return slot<0?current:st.mission_hits[slot];}
    };
    struct Grade {
        int stars=0,place=0;
        std::vector<Condition> tasks;
        bool meets(const ExamStateP& st,int rank)const{
            if(rank<=0||rank>place)return false;
            for(const auto& t:tasks)if(t.hits(st)<t.needed)return false;
            return true;
        }
    };
    std::vector<Grade> grades;
    bool requested=false,partial=false;
    int maximum=0;
    void restore(Core& c,const Data& db,const Json& row,const Tops& mode){
        if(!mode.tower)return;
        const auto& rows=field(row,"towerRanks");
        requested=!rows.empty()||field(row,"solverErrors").contains("towerRanks");
        if(!requested)return;
        partial=!rows.is_array()||rows.empty()||!mode.scoresKnown||mode.estimated;
        auto& st=c.g.st;
        for(const auto& entry:rows){
            auto stars=num(entry,"rank"),place=num(entry,"examBattleRank");
            if(stars<1||stars>3||place<1||place>INT32_MAX||!field(entry,"triggers").is_array()){
                partial=true;continue;
            }
            Grade grade{int(stars),int(place),{}};
            for(const auto& task:entry.at("triggers")){
                const auto key=str(task,"id");
                const auto need=num(task,"count",-1);
                auto current=num(task,"achieveCount",-1);
                if(current<0&&!key.empty())for(const auto& s:field(row,"statusList")){
                    if(str(s,"missionId")!=key)continue;
                    current=num(s,"achieveCount",-1);
                    if(current>0)break;
                }
                int id=db.id(key);
                const auto* tr=id<0?nullptr:trig_row(&c,id);
                Condition req;
                if(need<1||need>INT32_MAX||current<0||current>INT32_MAX-4096||key.empty()){
                    partial=true;req.text="条件或进度待核验";req.needed=1;
                }else{
                    req.needed=int(need);req.current=int(current);
                    req.text=tr?requirement(db,c,*tr):"特殊条件";
                    // An already earned hit cannot be lost, even if another
                    // rank references the same trigger at a higher threshold.
                    if(current<need){
                        bool supported=tr&&tr->n_phase==1&&(trig_has_phase(&c,tr,5)||
                            (trig_has_phase(&c,tr,23)&&tr->search<0));
                        if(supported){
                            for(int i=0;i<st.n_missions;++i)if(st.mission_trigger[i]==id){
                                if(st.mission_hits[i]!=current)partial=true;
                                req.slot=i;break;
                            }
                            if(req.slot<0&&st.n_missions<int(std::size(st.mission_trigger))){
                                req.slot=st.n_missions++;
                                st.mission_trigger[req.slot]=id;
                                st.mission_hits[req.slot]=int(current);
                            }
                        }
                        if(req.slot<0)partial=true;
                    }
                }
                grade.tasks.push_back(std::move(req));
            }
            maximum=std::max(maximum,grade.stars);
            grades.push_back(std::move(grade));
        }
        std::stable_sort(grades.begin(),grades.end(),[](const auto& a,const auto& b){return a.stars>b.stars;});
        if(!maximum)partial=true;
    }
    int stars(const ExamStateP& st,int place)const{
        for(const auto& grade:grades)if(grade.meets(st,place))return grade.stars;
        return 0;
    }
    bool active()const{return requested&&!partial&&!grades.empty();}
    Json preview(const ExamStateP& st,const Tops& mode,bool enabled)const{
        const auto place=mode.placement(st.score);
        const int result=active()?stars(st,place):0;
        string reason;
        Json lines=Json::array();
        const auto name=[](int n)->string{return n==3?"三星":n==2?"二星":n==1?"一星":"零星";};
        if(partial)reason="星级条件、进度或排名待核验";
        else if(mode.clearRank&&place>mode.clearRank)reason="尚未达到通关名次";
        for(const auto& grade:grades){
            string title=name(grade.stars)+" · 前 "+to_string(grade.place)+" 名";
            if(place>grade.place&&grade.stars>result&&reason.empty())reason=title;
            if(grade.tasks.empty())lines.push_back(title);
            for(const auto& task:grade.tasks){
                const int hit=task.hits(st);
                const auto progress=hit<0?string("待核验"):to_string(task.current)+" → "+to_string(hit)+"/"+to_string(task.needed);
                lines.push_back(title+" · "+task.text+" · "+progress);
                if(reason.empty()&&grade.stars>result&&hit<task.needed)reason=task.text+" 未达成";
            }
        }
        const bool complete=active()&&result==maximum&&(!mode.clearRank||place<=mode.clearRank);
        return {{"enabled",enabled},{"known",active()},{"stars",result},{"maximum",maximum},
                {"complete",complete},{"label",partial?"星级待核验":"预计"+name(result)},
                {"reason",reason},{"details",std::move(lines)}};
    }
};
