#include "ConsoleCatalog.h"
#include "BinaryData.h"
#include <set>

using namespace juce;

const std::vector<ConsoleModelInfo>& ConsoleCatalog::all()
{
    static const auto models = []
    {
        std::vector<ConsoleModelInfo> result;
        const auto text = String::fromUTF8 (BinaryData::consoles_json, (int) BinaryData::consoles_jsonSize);
        const auto root = JSON::parse (text);
        auto* rootObj = root.getDynamicObject();
        if (rootObj == nullptr) return result;
        auto* makers = rootObj->getProperty ("manufacturers").getArray();
        if (makers == nullptr) return result;

        for (const auto& makerVar : *makers)
        {
            auto* maker = makerVar.getDynamicObject();
            if (maker == nullptr || (bool) maker->getProperty ("hidden")) continue;
            const auto makerName = maker->getProperty ("manufacturer").toString();
            auto* seriesList = maker->getProperty ("series").getArray();
            if (seriesList == nullptr) continue;

            std::set<String> seen;   // some profiles repeat a model with different internal ids
            for (const auto& seriesVar : *seriesList)
            {
                auto* series = seriesVar.getDynamicObject();
                if (series == nullptr || (bool) series->getProperty ("hidden")) continue;
                const auto seriesName = series->getProperty ("seriesName").toString();
                const auto protocol = series->getProperty ("protocol").toString();
                const auto connection = series->getProperty ("connectionClass").toString();
                auto* modelList = series->getProperty ("models").getArray();
                if (modelList == nullptr) continue;

                for (const auto& modelVar : *modelList)
                {
                    auto* model = modelVar.getDynamicObject();
                    if (model == nullptr || (bool) model->getProperty ("internal")) continue;
                    ConsoleModelInfo info;
                    info.manufacturer = makerName;
                    info.series = seriesName;
                    info.model = model->getProperty ("modelName").toString();
                    info.protocol = protocol;
                    info.connectionClass = connection;
                    info.liveControl = protocol == "ui" && info.model == "Ui24";
                    if (! seen.insert (makerName + "|" + seriesName + "|" + info.model).second) continue;

                    if (auto* blocks = model->getProperty ("blocks").getArray())
                        for (const auto& b : *blocks)
                            if (auto* block = b.getDynamicObject();
                                block != nullptr && (int) block->getProperty ("type") == 0)
                                info.inputs = (int) block->getProperty ("count");
                    result.push_back (std::move (info));
                }
            }
        }
        return result;
    }();
    return models;
}
