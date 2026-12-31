#include "engine.h"

#include "rife_engine.h"
#include "vfg_engine.h"

EngineChoice createEngine(const EnginePaths& paths, const EngineOptions& options, EngineKind want) {
    std::string why;
    if (want != EngineKind::Rife) {
        const bool high = want == EngineKind::VfgHigh;
        try {
            return {VfgEngine::create(paths.vfg, paths.cache, options, high ? VfgMode::High : VfgMode::Medium), want,
                    high ? "NVIDIA VFG High" : "NVIDIA VFG Medium", ""};
        } catch (const OutOfVram&) { throw;  // bukan salah mesinnya; pemanggil yang memilih mesin lebih hemat
        } catch (const std::runtime_error& e) { why = e.what(); }
    }
    try {
        return {RifeEngine::create(paths.rife, paths.cache, options), EngineKind::Rife, options.halfFlow ? "RIFE 4.22 lite setengah" : "RIFE 4.22 lite", why};
    } catch (const OutOfVram&) { throw;
    } catch (const std::runtime_error& e) {
        if (why.empty()) throw;
        throw std::runtime_error(why + " RIFE sebagai cadangan juga gagal: " + e.what());
    }
}
