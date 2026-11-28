#pragma once

#include "SPADeploymentReview.h"
#include <array>

namespace asst::spa
{
// Client act3autochess wave templates, revision 7e560050b03c34661db1d322d008733072352b2a.
// Independent regulation 1-20 use the same ordinary layouts in rounds 1-13.
// Points are the authored flight start, MOVE checkpoints and exit projected
// into the solo field grid. All ten preparation maps use the same anchors.
inline AirRoutes solo_regulation_air_routes(int round)
{
    static constexpr std::array<BoardCell, 10> opening {
        { { 10, 4 }, { 9, 4 }, { 9, 1 }, { 7, 1 }, { 7, 4 }, { 5, 4 }, { 5, 1 }, { 4, 1 }, { 4, 4 }, { 2, 4 } }
    };
    static constexpr std::array<BoardCell, 10> lower_loop {
        { { 10, 4 }, { 8, 4 }, { 8, 1 }, { 5, 1 }, { 5, 4 }, { 4, 4 }, { 4, 1 }, { 3, 1 }, { 3, 4 }, { 2, 4 } }
    };
    static constexpr std::array<BoardCell, 12> upper_loop { { { 10, 1 },
                                                              { 9, 1 },
                                                              { 9, 4 },
                                                              { 7, 4 },
                                                              { 7, 1 },
                                                              { 6, 1 },
                                                              { 6, 4 },
                                                              { 5, 4 },
                                                              { 5, 1 },
                                                              { 4, 1 },
                                                              { 4, 4 },
                                                              { 2, 4 } } };
    static constexpr std::array<BoardCell, 10> lower_crossing {
        { { 10, 4 }, { 8, 4 }, { 8, 2 }, { 6, 2 }, { 6, 3 }, { 5, 3 }, { 5, 2 }, { 3, 2 }, { 3, 4 }, { 2, 4 } }
    };
    static constexpr std::array<BoardCell, 10> upper_lower_sweep {
        { { 10, 1 }, { 9, 1 }, { 8, 2 }, { 6, 2 }, { 6, 4 }, { 5, 4 }, { 5, 2 }, { 4, 2 }, { 4, 4 }, { 2, 4 } }
    };
    static constexpr std::array<BoardCell, 10> upper_crossing {
        { { 10, 1 }, { 9, 1 }, { 8, 2 }, { 6, 2 }, { 6, 3 }, { 5, 3 }, { 5, 2 }, { 3, 2 }, { 3, 4 }, { 2, 4 } }
    };
    static constexpr std::array<BoardCell, 10> upper_wide_crossing {
        { { 10, 1 }, { 9, 1 }, { 8, 2 }, { 6, 2 }, { 6, 4 }, { 5, 4 }, { 5, 2 }, { 3, 2 }, { 3, 4 }, { 2, 4 } }
    };
    switch (round) {
    case 1:
    case 2:
    case 3:
        return { opening };
    case 4:
        return { lower_loop, upper_loop };
    case 5:
    case 6:
    case 7:
        return { lower_loop, upper_loop, lower_crossing };
    case 8:
        return { lower_loop, upper_loop, lower_crossing, upper_lower_sweep };
    case 9:
    case 10:
        return { lower_loop, upper_loop, upper_crossing };
    case 11:
        return { lower_loop, upper_loop, lower_crossing, upper_crossing, upper_wide_crossing };
    case 12:
    case 13:
        return { lower_loop, upper_loop, lower_crossing, upper_crossing };
    default:
        return {};
    }
}
}
