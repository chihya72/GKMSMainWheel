#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <mutex>
#include <memory>
#include <stdexcept>
#include <vector>
#include <string>
#include <nlohmann/json.hpp>

namespace ExamMobile {
// Masks use the slots the user sees, not the compacted native drink array.
struct SolveConditions {
    using Json=nlohmann::json;
    unsigned allowed=15;
    int minimumHp=0;
    bool limitShare=false;
    std::array<int,3> share{20,60,20};
    int tolerance=3;
    bool operator==(const SolveConditions& b) const{
        return allowed==b.allowed&&minimumHp==b.minimumHp&&limitShare==b.limitShare&&
               share==b.share&&tolerance==b.tolerance;
    }
    bool operator!=(const SolveConditions& b)const{return !(*this==b);}
    bool constrained()const{return minimumHp>0||limitShare;}
    bool valid()const{
        return allowed<=15&&minimumHp>=0&&tolerance>=0&&tolerance<=100&&
            std::all_of(share.begin(),share.end(),[](int v){return v>=0&&v<=100;})&&
            share[0]+share[1]+share[2]==100;
    }
    void setShare(int index,int value,int locked=-1){
        if(index<0||index>2||index==locked||locked>2||locked< -1)return;
        const int cap=locked<0?100:100-share[locked];
        const auto next=std::clamp(value,0,cap);
        const int left=cap-next;
        int a=(index+1)%3,b=(index+2)%3;
        if(locked>=0)share[a==locked?b:a]=left;
        else{
            const int prev=cap-share[index];
            share[a]=prev?(share[a]*left+prev/2)/prev:left/2;
            share[b]=left-share[a];
        }
        share[index]=next;limitShare=true;
    }
    Json describe()const{
        return {{"allowed",allowed},{"minimumHp",minimumHp},{"limitShare",limitShare},
                {"share",share},{"tolerance",tolerance}};
    }
    // 0 is feasible. For near misses, use the largest per-colour excess in
    // hundredths of a percentage point. Never round a miss into a hit.
    template<class S> int64_t gap(const S& st)const{
        int64_t shortfall=minimumHp?std::max<int64_t>(0,int64_t(minimumHp)-st.stamina):0;
        if(!limitShare)return shortfall;
        const auto score=st.score;
        if(!splitKnown(st))return 1000000000000LL+shortfall;
        int64_t worst=0;
        const int64_t points[]={st.score_vocal,st.score_dance,st.score_visual};
        for(int i=0;i<3;++i){
            const auto diff=points[i]*100-score*share[i];
            worst=std::max<int64_t>(worst,(diff<0?-diff:diff)-score*tolerance);
        }
        return shortfall*10001+(worst*100+score-1)/score;
    }
    template<class S> static bool splitKnown(const S& s){
        return s.score>0&&s.score<=INT32_MAX&&s.score_vocal>=0&&s.score_dance>=0&&s.score_visual>=0&&
               s.score_vocal<=s.score&&s.score_dance<=s.score&&s.score_visual<=s.score&&
               s.score_vocal+s.score_dance+s.score_visual==s.score;
    }
    // Largest remainders, one decimal place, exactly 100.0% in the UI.
    template<class S> static Json breakdown(const S& s){
        if(!splitKnown(s))return nullptr;
        const int64_t points[]={s.score_vocal,s.score_dance,s.score_visual};
        std::array<int,3> parts{}; int64_t remainders[3];int extra=1000;
        for(int i=0;i<3;++i){
            parts[i]=int(points[i]*1000/s.score);
            extra-=parts[i];remainders[i]=points[i]*1000%s.score;
        }
        while(extra-->0){
            const int pos=int(std::max_element(remainders,remainders+3)-remainders);
            ++parts[pos];remainders[pos]=-1;
        }
        return {{"points",{points[0],points[1],points[2]}},{"tenths",parts}};
    }
};

// Stable snapshot shared by the foreground editor and both search workers.
// A new exam starts with unrestricted drinks and no HP or colour target.
struct ConditionView {
    using Json=nlohmann::json;
    struct Bottle {
        std::string id,name;
        unsigned bit=0;
    };
    int64_t game=-1,session=-1,seed=-1;
    int capacity=0,maxHp=0;
    unsigned available=0;
    bool shareAvailable=false,ambiguous=false;
    uint64_t revision=0;
    SolveConditions options;
    std::vector<Bottle> bottles;
    bool sameExam(const ConditionView& b)const{
        return game==b.game&&session==b.session&&seed==b.seed;
    }
    bool sameStock(const ConditionView& b)const{
        if(available!=b.available||bottles.size()!=b.bottles.size())return false;
        for(size_t i=0;i<bottles.size();++i)if(bottles[i].id!=b.bottles[i].id)return false;
        return true;
    }
    unsigned reserved()const{
        unsigned bits=0;
        for(size_t i=0;i<bottles.size();++i)
            if(!(options.allowed&bottles[i].bit))bits|=1u<<i;
        return bits;
    }
    explicit ConditionView(const Json& row){
        game=row.value("game",int64_t(-1));session=row.value("session",int64_t(-1));
        seed=row.value("seed",int64_t(-1));
        maxHp=row.value("maxStamina",0);
        auto list=row.find("drinkList");int index=0;
        if(list!=row.end()&&list->is_array())for(const auto& d:*list){
            if(index>=4)throw std::runtime_error("饮料槽位超过四个");
            const unsigned bit=1u<<index++;
            if(d.is_null())continue;
            if(!d.is_object())throw std::runtime_error("饮料信息未读全");
            auto id=d.value("id",std::string());
            bottles.push_back({id,d.value("name",id),bit});available|=bit;
        }
        auto cap=row.find("produceDrinkPossessLimit");
        const int slots=cap!=row.end()&&cap->is_number_integer()?cap->get<int>():index;
        capacity=std::clamp((std::max)(index,slots),0,4);
        options.allowed=available;
        const auto mode=row.value("mode",std::string());
        const int64_t score=row.value("judgeParameter",int64_t(0));
        int64_t sum=0;
        shareAvailable=mode=="Audition"||mode=="AuditionRefine"||mode=="Tower"||
                       mode=="SeminarAudition"||mode=="TourManual"||mode=="Competition";
        for(auto key:{"judgeParameterVocal","judgeParameterDance","judgeParameterVisual"}){
            auto it=row.find(key);
            if(it==row.end()||!it->is_number_integer()||*it<0||*it>INT32_MAX)shareAvailable=false;
            else sum+=it->get<int64_t>();
        }
        shareAvailable&=sum==score;
    }
    void inherit(const ConditionView& previous){
        if(!sameExam(previous))return;
        options=previous.options;
        revision=previous.revision;
        if(sameStock(previous)){ambiguous=previous.ambiguous;return;}
        options.allowed=0;
        // Enumerate all order-preserving deletions (at most 16). When
        // identical bottles cannot be distinguished, reserve rather than
        // consuming a possible protected bottle.
        unsigned yes=0,no=0;
        for(unsigned set=0;set<(1u<<previous.bottles.size());++set){
            unsigned subset=0;size_t j=0;bool ok=true;
            for(size_t i=0;i<previous.bottles.size();++i)if(set&(1u<<i)){
                if(j>=bottles.size()||bottles[j].id!=previous.bottles[i].id){ok=false;break;}
                if(previous.options.allowed&previous.bottles[i].bit)subset|=bottles[j].bit;
                ++j;
            }
            if(ok&&j==bottles.size()){yes|=subset;no|=available&~subset;}
        }
        ambiguous=(yes&no)!=0||(yes|no)!=available;
        options.allowed=yes&~no;
    }
    std::string invalid()const{
        if(!options.valid()||(options.allowed&~available))return "求解条件无效，请重新设置";
        if(options.minimumHp>maxHp)return "结算体力下限超过当前体力上限";
        if(options.limitShare&&!shareAvailable)return "当前局面无法核实三色得分";
        return {};
    }
};

class ConditionBook {
    std::mutex mutex;
    std::unique_ptr<ConditionView> saved;
    uint64_t serial=0;
public:
    ConditionView read(const nlohmann::json& row){
        ConditionView result(row);
        std::lock_guard guard(mutex);
        if(saved)result.inherit(*saved);
        return result;
    }
    // Only Apply commits the editor's draft. Background reads never rebind
    // storage to an old hand. The caller invalidates the previous job on success.
    bool apply(const nlohmann::json& current,const ConditionView& draft){
        ConditionView next(current);
        std::lock_guard guard(mutex);
        if(!next.sameExam(draft)||!next.sameStock(draft)||next.game<0||
           (saved&&saved->sameExam(next)&&draft.revision!=saved->revision))return false;
        next.options=draft.options;
        if(!next.invalid().empty())return false;
        next.revision=++serial;saved=std::make_unique<ConditionView>(std::move(next));
        return true;
    }
    void clear(){std::lock_guard guard(mutex);saved.reset();}
};
inline ConditionBook& conditionBook(){static ConditionBook book;return book;}
}
