// Offline JSON Lines front end. Keep the production time budget and objectives.
#include <fstream>
#include <iostream>
#include "Engine.inl"

int main(int argc, char** argv) {
    using namespace ExamMobile;
    if (argc != 2) {
        std::cerr << "usage: solve.exe solver-v1.json\n";
        return 2;
    }
    std::ifstream stream(argv[1], std::ios::binary);
    const string payload((std::istreambuf_iterator<char>(stream)), {});
    string error;
    if (!InspectPack(payload, true, error)) {
        std::cerr << error << '\n';
        return 1;
    }
    for (string line; std::getline(std::cin, line); ) {
        try {
            const auto request = Json::parse(line);
            const auto& row = request.at("row");
            const auto seconds = bounded(request, "seconds", 1, 60, 3);
            preferredSeconds = seconds;
            prioritizeMissions = request.value("prioritizeMissions", true);
            if (request.contains("conditions")) {
                auto draft = conditionBook().read(row);
                auto& options = draft.options;
                const auto& v = request.at("conditions");
                keys(v, {"allowed", "minimumHp", "share", "tolerance"});
                options.allowed = bounded(v, "allowed", 0, 15, draft.available);
                options.minimumHp = bounded(v, "minimumHp", 0, draft.maxHp, 0);
                options.limitShare = v.contains("share");
                if (options.limitShare) {
                    const auto& share = v.at("share");
                    requirePack(share.is_array() && share.size() == 3);
                    for (int i = 0; i < 3; ++i) {
                        requirePack(share[i].is_number_integer() && share[i] >= 0 && share[i] <= 100);
                        options.share[i] = share[i].get<int>();
                    }
                }
                options.tolerance = bounded(v, "tolerance", 0, 100, 3);
                if (!conditionBook().apply(row, draft)) throw Error("Invalid conditions or missing game ID");
            }
            Json output;
            auto send = [&](Json result) { output = std::move(result); };
            if (request.contains("select")) {
                const auto& pick = request.at("select");
                const int low = bounded(pick, "min", 0, GKMS_MAX_CARDS);
                SolveSelector(row, low, bounded(pick, "max", low, GKMS_MAX_CARDS), []{return true;}, send);
            } else {
                Solve(row, seconds, false, 0, []{return true;}, send);
            }
            if (output.is_null()) throw Error("No solver result");
            std::cout << output.dump() << std::endl;
        } catch (const std::exception& e) {
            std::cout << Json{{"error", e.what()}}.dump() << std::endl;
        }
    }
}
