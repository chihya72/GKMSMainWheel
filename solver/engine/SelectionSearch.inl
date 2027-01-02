// One answer is an ordinal, not a saved set of card instances. Rebuild the
// legal pool at each prompt so that earlier picks can move cards or open
// entirely different prompts.
struct SelectionCursor {
    int ordinal=0;
    uint16_t pool=0;
    uint8_t low=0,high=0;

    // C(256,8) and all intermediate products fit in uint64_t.
    static uint64_t choose(int n,int k){
        if(k>n)return 0;
        uint64_t result=1;
        for(int i=1;i<=k;++i)result=result*(n-i+1)/i;
        return result;
    }
    // Alternate between the two halves recursively. Uneven ranges give
    // their extra entry to the even ordinals, so this is a permutation.
    static uint64_t spread(uint64_t index,uint64_t size){
        uint64_t base=0;
        while(index){
            const auto left=(size+1)/2;
            if(index&1){base+=left;size-=left;}
            else size=left;
            index>>=1;
        }
        return base;
    }
    // Round-robin over sizes, starting with the maximum and then the
    // minimum. Exhausted sizes drop out without leaving gaps in the order.
    int answer(int64_t* picks,bool& more)const{
        std::array<uint64_t,GKMS_MAX_SMALL+1> ways{};
        uint64_t total=0;
        for(int k=low;k<=high;++k)total+=ways[k]=choose(pool,k);
        const uint64_t index=ordinal;
        if(index>=total)return -1;
        more=index+1<total;
        auto used=[&](uint64_t rounds){
            uint64_t n=0;
            for(int k=low;k<=high;++k)n+=std::min(ways[k],rounds);
            return n;
        };
        uint64_t round=0,end=index;
        while(round<end){
            const auto mid=(round+end+1)/2;
            if(used(mid)<=index)round=mid;
            else end=mid-1;
        }
        auto offset=index-used(round);
        for(int i=0;i<=high-low;++i){
            const int size=i?low+i-1:high;
            if(round>=ways[size])continue;
            if(offset){--offset;continue;}
            auto rank=round?spread(round-1,ways[size]-1):ways[size]-1;
            if(size!=high)rank=ways[size]-1-rank;
            // Unrank a combination in increasing slot order. Find the
            // largest slot x whose C(x,k) does not exceed the remaining rank.
            int bound=pool;
            for(int k=size;k>0;--k){
                int first=k-1,last=bound-1;
                while(first<last){
                    const int mid=(first+last+1)/2;
                    if(choose(mid,k)<=rank)first=mid;
                    else last=mid-1;
                }
                picks[k-1]=first;
                bound=first;
                rank-=choose(first,k);
            }
            return size;
        }
        return -1;
    }
};
struct SelectionTrace : BindLog {
    struct Prefix {
        std::array<SelectionCursor,GK_BIND_SELECTS> groups{};
        int kept=0;
    } path;
    std::vector<Prefix> pending;
    size_t head=0;
    std::array<bool,GK_BIND_SELECTS> more{};
    struct Fixed { int effect; std::vector<int> ids; };
    const std::vector<Fixed>* confirmed=nullptr;
    int depth=0;
    bool invalid=false,truncated=false;
    void begin(){
        if(head<pending.size()){
            path=pending[head++];
            if(head==pending.size()){pending.clear();head=0;}
        }else path={};
        depth=n_events=n_selects=overflow=0;
        invalid=false;
    }
    static int select(void* raw,int32_t effect,int64_t minimum,int64_t maximum,
                      const int32_t* slots,int32_t count,int64_t* picks){
        auto& trace=*static_cast<SelectionTrace*>(static_cast<Core*>(raw)->blog);
        if(!minimum&&!maximum)return -1;
        if(trace.depth>=GK_BIND_SELECTS||count<0||count>GK_BIND_CANDS||
           minimum<0||maximum<0||(maximum&&minimum>maximum)){
            trace.invalid=true;return 0;
        }
        const auto low=int(std::min<int64_t>(minimum,count));
        const auto high=int(std::min<int64_t>(maximum?maximum:minimum,count));
        if(high>GKMS_MAX_SMALL){trace.invalid=true;return 0;}
        if(trace.confirmed&&size_t(trace.depth)<trace.confirmed->size()){
            const auto& fixed=trace.confirmed->at(trace.depth);
            trace.more[trace.depth++]=false;
            if(fixed.effect!=effect||int(fixed.ids.size())<low||int(fixed.ids.size())>high){
                trace.invalid=true;return 0;
            }
            int n=0;
            for(int i=0;i<count;++i){
                auto& id=static_cast<Core*>(raw)->g.cards[slots[i]].number;
                if(!id.g&&std::find(fixed.ids.begin(),fixed.ids.end(),id.n)!=fixed.ids.end()){
                    if(n>=high){trace.invalid=true;return 0;}
                    picks[n++]=i;
                }
            }
            if(n!=int(fixed.ids.size()))trace.invalid=true;
            return n;
        }
        auto& group=trace.path.groups[trace.depth];
        if(trace.depth>=trace.path.kept){
            group={0,uint16_t(count),uint8_t(low),uint8_t(high)};
        }else if(group.pool!=count||group.low!=low||group.high!=high){
            trace.invalid=true;return 0;
        }
        const int n=group.answer(picks,trace.more[trace.depth]);
        if(n<0){trace.invalid=true;return 0;}
        ++trace.depth;
        return n;
    }
    bool advance(int remaining=INT32_MAX){
        if(head>512&&head*2>=pending.size()){
            pending.erase(pending.begin(),pending.begin()+head);head=0;
        }
        // Breadth first by the sum of answer ordinals. Every nonzero path
        // has exactly one parent: decrement its last nonzero ordinal. Thus a
        // first answer with many descendants cannot monopolize the budget.
        for(int i=std::max(0,path.kept-1);i<depth;++i){
            if(!more[i])continue;
            if(remaining<=0||pending.size()-head>=size_t(remaining)){truncated=true;break;}
            auto& next=pending.emplace_back(path);
            next.kept=i+1;
            ++next.groups[i].ordinal;
        }
        return head<pending.size();
    }
};
static bool visitSelections(const Core& root,int kind,int index,int limit,
        const std::function<bool()>& current,const std::function<void(const Core&,const SelectionTrace&)>& visit){
    if(root.g.st.select_index_queue.n||root.g.s_finished)return false;
    auto child=std::make_unique<Core>();
    auto log=std::make_unique<SelectionTrace>();
    bool complete=true;
    do{
        if(limit--<=0||!current())return false;
        core_copy(child.get(),&root);
        child->blog=log.get();
        child->select_cb=&SelectionTrace::select;
        log->begin();
        const bool failed=session_step(child.get(),kind,index)!=0||child->unsup;
        child->blog=nullptr;child->select_cb=nullptr;
        if(failed||log->overflow||log->invalid||log->n_selects!=log->depth||log->depth<log->path.kept)
            complete=false;
        else if(log->depth)visit(*child,*log);
    }while(log->advance(limit));
    return complete&&!log->truncated;
}
