#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace ExamMobile {
// The same target is used before the worker starts and when restoring a snapshot.
struct Tops {
    using Json=nlohmann::json;
    static constexpr int64_t maxScore=2147483647;
    static constexpr int lastSection=10;
    bool lesson=false, ordinaryLesson=false, audition=false, tower=false, estimated=false, scoresKnown=false;
    bool seminar=false, ordinaryExam=false, tour=false;
    int clearRank=0;
    bool ranked() const {return ordinaryExam;}
    bool guaranteed() const {return ordinaryExam&&scoresKnown&&clearRank>int(opponents.size());}
    int64_t rankTarget() const {
        if(!scoresKnown||clearRank<=0||size_t(clearRank)>opponents.size())return 0;
        return opponents[size_t(clearRank-1)];
    }
    struct Grade {int64_t minimum; int code;};
    std::vector<Grade> grades;
    std::string tourGrade(int64_t score) const {
        static constexpr const char* names[]={"","F","E","D","C","C+","B","B+","A","A+","S","S+","SS","SS+"};
        for(const auto& grade:grades)if(score>=grade.minimum)return names[grade.code];
        return {};
    }
    int section=0;
    std::vector<int64_t> opponents;
    std::string label(int64_t score) const {
        if(course()){
            if(perfect&&score>=perfect)return "预计完美";
            if(success&&score>=success)return "预计成功";
            return success?"未达成功线":"课程";
        }
        if(tour)return !perfect?"目标未知":score>=perfect?"达到巡演目标":"未达巡演目标";
        if(!scoresKnown)return "排名未知";
        if(guaranteed())return "名次已达标";
        if(estimated)return target()&&score>=target()?(ordinaryExam?"预计晋级":"预计第一"):"排名待定";
        if(score==rival)return "并列第一";
        int rank=1;
        for(auto n:opponents)rank+=n>score;
        return "预计第 "+std::to_string(rank)+" 名";
    }
    std::string lineLabel() const {
        if(tour)return "巡演目标";
        if(ordinaryExam)return estimated?"晋级线估算":"晋级线";
        return course()?(perfect?"完美线":"成功线"):estimated?"争一估算":"争一目标";
    }
    int64_t success=0, perfect=0, rival=0;
    bool active() const {return lesson||audition;}
    bool course() const {return lesson||ordinaryLesson;}
    bool finalExam() const {return audition&&section==lastSection;}
    bool canCarry() const {return audition&&section>0&&section<lastSection;}
    int64_t target() const {
        if(course()||tour)return perfect?perfect:success;
        // GetCurrentAuditionRank counts strictly higher opponents. Ties
        // qualify, including the last TOPS audition and the score ceiling.
        if(ordinaryExam)return rankTarget();
        return rival;
    }
    int placement(int64_t score) const {
        if(!scoresKnown)return 0;
        int place=1;
        for(auto n:opponents)place+=n>score;
        return place;
    }
    static int64_t number(const Json& row,const char* key,int64_t missing=0){
        auto it=row.find(key);
        if(it==row.end()||!it->is_number_integer())return missing;
        auto x=it->get<int64_t>();
        return x>=0&&x<=maxScore?x:missing;
    }
    explicit Tops(const Json& row){
        auto mode=row.find("mode");
        if(mode==row.end())return;
        lesson=*mode=="LessonRefine";
        seminar=*mode=="Seminar";
        ordinaryLesson=*mode=="Lesson"||seminar;
        ordinaryExam=*mode=="Audition"||*mode=="SeminarAudition";
        tour=*mode=="TourManual";
        audition=*mode=="AuditionRefine";
        tower=*mode=="Tower";
        if(tour){
            auto limit=row.find("hasLimit");
            if(limit!=row.end()&&*limit==true)perfect=number(row,"limitBorder");
            auto list=row.find("tourGrades");
            if(list!=row.end()&&list->is_array()){
                int64_t previous=maxScore;
                for(const auto& entry:*list){
                    auto threshold=number(entry,"threshold",-1),code=number(entry,"grade");
                    if(threshold<0||threshold>previous||code<1||code>13){grades.clear();break;}
                    previous=threshold;
                    grades.push_back({threshold,int(code)});
                }
                for(const auto& grade:grades)if(!perfect||grade.minimum<=perfect){
                    if(grade.minimum>0)perfect=grade.minimum;
                    break;
                }
            }
            return;
        }
        if(!active()&&!ordinaryLesson&&!tower&&!ordinaryExam)return;
        section=int(number(row,"refineSectionNumber"));
        if(course()){
            success=number(row,"clearBorder");
            perfect=number(row,"limitBorder");
            // The success threshold by itself is not evidence of a score cap.
            auto limit=row.find("hasLimit");
            if(perfect<success||(limit!=row.end()&&*limit!=true))perfect=0;
            return;
        }
        clearRank=int(number(row,"clearBorder"));
        auto npcs=row.find("auditionNpcDataList");
        if(npcs==row.end()||!npcs->is_array()||npcs->empty())return;
        const auto limit=number(row,"limitTurn"), turn=number(row,"turn");
        if(limit<1||turn<1||turn>limit+number(row,"extraTurn"))return;
        const auto fixed=row.find("isStaticNpcScore");
        int64_t top=0;
        for(const auto& npc:*npcs){
            auto current=number(npc,"currentScore",-1);
            int64_t total=-1;
            if(fixed!=row.end()&&*fixed==true&&(current>0||(tower&&current==0)))total=current;
            auto schedule=npc.find("scoreList");
            if(total<0&&current>=0&&schedule!=npc.end()&&schedule->is_array()&&schedule->size()==size_t(limit)){
                int64_t sum=0,prefix=0,index=0;
                for(const auto& part:*schedule){
                    auto delta=part.is_number_integer()?part.get<int64_t>():-1;
                    if(delta<0||delta>maxScore-sum){sum=-1;break;}
                    sum+=delta;
                    if(++index<turn)prefix=sum;
                }
                if(sum>0&&prefix==current)total=sum;
            }
            if(total<0){
                auto lo=number(npc,"scoreMin",-1),hi=number(npc,"scoreMax",-1);
                if(lo<0||hi<lo||hi<=0||hi<current)return;
                total=hi;
                estimated=true;
            }
            opponents.push_back(total);
            top=(std::max)(top,total);
        }
        std::sort(opponents.begin(),opponents.end(),[](int64_t a,int64_t b){return a>b;});
        rival=top;
        scoresKnown=true;
    }
};
} // namespace ExamMobile
