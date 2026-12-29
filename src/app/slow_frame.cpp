#include "protekt/app/slow_frame.hpp"

#include <iomanip>
#include <ostream>
#include <sstream>

namespace protekt::app {

std::string SlowFrameLog::format(const FrameRecord& r) const {
    const bool slow = r.total_ms >= static_cast<double>(threshold_ms_);
    const game::FrameTimings& b = r.build;
    const render::FrameTimes& t = r.render;
    // One line, short enough to read in a console and to paste whole: every number is
    // milliseconds to a tenth, and every group is one word and its parts.
    std::ostringstream line;
    line << std::fixed << std::setprecision(1);
    line << "protekt-game: " << (slow ? "slow" : "first") << " frame " << r.frame << " tick "
         << r.tick << ' ' << r.total_ms << " ms (dt " << r.since_last_ms << ") | poll " << r.poll_ms
         << " cmd " << r.command_ms << " step " << r.step_ms << " prep " << r.prep_ms << " | build "
         << b.total_ms << " [terr " << b.terrain_ms << " sky " << b.sky_and_shadows_ms << " unit "
         << b.units_ms << " fx " << b.world_effects_ms << " smooth " << b.smooth_ms << " fog "
         << b.fog_ms << " scen " << b.scenery_ms << " hud " << b.hud_ms << "] | present "
         << r.present_ms << " [setup " << t.setup_ms << " up " << t.upload_ms << " rec "
         << t.record_ms << " sub " << t.submit_ms << " wait " << t.wait_ms << " rb "
         << t.readback_ms << " resize " << t.resize_ms << " blit " << t.blit_ms << " acq "
         << t.acquire_ms << " show " << t.show_ms << "] | bake " << r.tiles_built << " tiles "
         << r.overlay_changes << " ovl | dump " << r.dump_ms;
    return line.str();
}

bool SlowFrameLog::note(const FrameRecord& record, std::ostream& out) const {
    if (!wants(record)) {
        return false;
    }
    out << format(record) << '\n';
    return true;
}

} // namespace protekt::app
