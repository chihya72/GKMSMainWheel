// Included inside Position. Competition changes idol before advancing the
// turn. ChangeIdol replaces the active deck and stamina, so a continuation
// with the outgoing idol's cards cannot stand in for the next section.
struct CompetitionScope {
    bool active=false,known=false,partial=false;
    int index=-1,count=0;
    int64_t start=0,end=0,examEnd=0,sectionScore=-1;
} competition;

string competitionNote() const {
    if(!competition.partial)return {};
    return competition.known?"仅预测当前分段，换人后重新计算":"换人回合未读全，仅预测本回合";
}

void restoreCompetition(){
    if(str(row,"mode")!="Competition"&&num(row,"exam_type",-1)!=9)return;
    auto& scope=competition;
    auto& st=core->g.st;
    scope.active=true;
    scope.examEnd=st.limit_turn+st.extra_turns;
    scope.end=st.turn;
    const auto& order=field(row,"competitionSectionByTurn");
    const auto count=num(row,"competitionIdolCount",-1);
    const auto index=num(row,"competitionSectionIndex",-1);
    // ExamParameterModel.GetCompetitionSectionIndex uses each idol's turn
    // allotment. Neither three sections nor an even split is guaranteed.
    if(count>0&&count<=32&&index>=0&&index<count){
        scope.count=int(count);
        scope.index=int(index);
        bool valid=st.extra_turns>=0&&st.turn>=1&&scope.examEnd<=32&&
                   order.is_array()&&int64_t(order.size())==scope.examEnd;
        int previous=-1;
        int64_t first=0,last=0,turn=0;
        if(valid)for(const auto& id:order){
            ++turn;
            if(!id.is_number_integer()||id<0||id>=count||id<previous||id>previous+1){
                valid=false;break;
            }
            previous=id.get<int>();
            if(previous==index){
                if(!first)first=turn;
                last=turn;
            }
        }
        if(valid&&previous==count-1&&first>0&&first<=st.turn&&st.turn<=last){
            scope.known=true;
            scope.start=first;
            scope.end=last;
        }
        // GetSectionScore falls back to the current total on missing turn
        // logs. Only use a breakdown that reconciles with the observed score.
        const auto& scores=field(row,"competitionSectionScores");
        if(scores.is_array()&&int64_t(scores.size())==index+1){
            int64_t sum=0;
            for(const auto& score:scores){
                if(!score.is_number_integer()||score<0||score>INT32_MAX){sum=-1;break;}
                sum+=score.get<int64_t>();
            }
            if(sum>=0&&sum==num(row,"judgeParameter",-1))
                scope.sectionScore=scores.back().get<int64_t>();
        }
        if(index==0)scope.sectionScore=num(row,"judgeParameter",-1);
    }
    scope.partial=!scope.known||scope.end<scope.examEnd;
    if(!scope.partial)return;
    // Keep global remaining-turn predicates accurate. Only the search and
    // session stop at this boundary. Extra turns belong to the final idol.
    st.limit_turn=scope.examEnd;
    st.extra_turns=0;
    rd.limit_turn=scope.end;
    warn(competitionNote());
}

void annotateCompetition(Json& result)const{
    const auto& scope=competition;
    if(!scope.active)return;
    result["scoreScope"]=scope.partial?"section":"exam";
    Json info={{"known",scope.known},{"partial",scope.partial},
               {"sectionIndex",scope.index},{"sectionCount",scope.count},
               {"startTurn",scope.start},{"endTurn",scope.end},{"examEndTurn",scope.examEnd},
               {"nextSectionSimulated",false},{"sectionScore",nullptr}};
    const auto score=num(result,"score",-1),current=num(row,"judgeParameter",-1);
    if(score>=0&&current>=0){
        info["projectedTotal"]=score;
        info["projectedGain"]=score-current;
        if(scope.known&&scope.sectionScore>=0)
            info["sectionScore"]=scope.sectionScore+(score-current);
    }
    if(scope.partial){
        info["reason"]=scope.known?"换人将切换牌堆和体力，等待下一段实际局面":"分段信息不完整，无法确定换人回合";
        result["incomplete"]=true;
        result["targetVerified"]=false;
        result["targetMet"]=false;
        result["scoreMet"]=false;
        result["captureWarning"]=competitionNote();
    }
    result["competition"]=info;
    if(result.contains("detail")&&result["detail"].is_object())result["detail"]["competition"]=info;
}
