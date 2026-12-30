#pragma once
#include <atomic>
#include <mutex>
#include <algorithm>
#include <functional>
#include <string>
#include <cstdint>

namespace ExamMobile {
inline constexpr size_t PackLimit=768*1024;
inline std::atomic_bool solving{false};
inline std::atomic<int> goalMode{0}, manualTarget{0};
inline std::atomic<int> preferredSeconds{3};
inline std::atomic<bool> prioritizeMissions{true};
inline std::atomic<bool> continuous{false};
struct ShownAction {
    int64_t game=-1,seed=-1,played=-1,score=-1;
    int card=-1;
    std::string action;
};
inline std::mutex shownMutex;
inline ShownAction shownAction;
inline ShownAction LastShown(){
    std::lock_guard lock(shownMutex);
    return shownAction;
}
template<class Json> inline void MarkShown(const Json& view,const Json& result){
    if(!result.contains("next"))return;
    const auto seed=view.find("seed");
    if(seed==view.end()||!seed->is_number_integer())return;
    ShownAction action{view.value("game",int64_t(-1)),seed->template get<int64_t>(),
        view.value("examCardPlayCount",int64_t(-1)),result.value("score",int64_t(-1)),
        result.value("firstCard",-1),result.value("next","")};
    std::lock_guard lock(shownMutex);
    shownAction=std::move(action);
}
inline constexpr char BusyMessage[]="正在求解，请先停止求解或退出当前对局，再检查更新";
int InspectPack(const std::string& payload, bool activate, std::string& error,
                const std::function<void(int)>& persist={});
int ActivePack();
}
