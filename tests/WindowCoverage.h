// Reference glass and trim coordinates in the Solitude and Windhelm texture atlases.
#pragma once
#include "config/Aperture.h"
#include <array>

inline constexpr std::array solitudeGlass{
    ws::UVPoint{570, 830},   ws::UVPoint{660, 830},   ws::UVPoint{750, 830},   ws::UVPoint{840, 830},
    ws::UVPoint{570, 1630},  ws::UVPoint{660, 1630},  ws::UVPoint{750, 1630},  ws::UVPoint{840, 1630},
    ws::UVPoint{580, 750},   ws::UVPoint{840, 750},   ws::UVPoint{580, 1550},  ws::UVPoint{840, 1550},
    ws::UVPoint{680, 930},   ws::UVPoint{760, 1047},  ws::UVPoint{680, 1730},  ws::UVPoint{760, 1847},
    ws::UVPoint{1020, 330},  ws::UVPoint{1280, 630},  ws::UVPoint{1140, 140},  ws::UVPoint{1230, 1400},
    ws::UVPoint{1310, 1620}, ws::UVPoint{1420, 1400}, ws::UVPoint{1500, 1620}, ws::UVPoint{1660, 1400},
    ws::UVPoint{1740, 1620}, ws::UVPoint{1850, 1400}, ws::UVPoint{1930, 1620}, ws::UVPoint{1252, 1218},
    ws::UVPoint{1908, 1220}, ws::UVPoint{1268, 1088}, ws::UVPoint{1892, 1090}, ws::UVPoint{1365, 943},
    ws::UVPoint{1797, 943},  ws::UVPoint{1530, 745},  ws::UVPoint{1630, 745}};
inline constexpr std::array solitudeOpaque{
    ws::UVPoint{300, 800},   ws::UVPoint{400, 1600},  ws::UVPoint{950, 1200},  ws::UVPoint{1000, 900},
    ws::UVPoint{620, 830},   ws::UVPoint{708, 830},   ws::UVPoint{796, 830},   ws::UVPoint{708, 1770},
    ws::UVPoint{570, 880},   ws::UVPoint{570, 1682},  ws::UVPoint{708, 970},   ws::UVPoint{708, 1770},
    ws::UVPoint{1180, 1400}, ws::UVPoint{1270, 1400}, ws::UVPoint{1365, 1400}, ws::UVPoint{1580, 1400},
    ws::UVPoint{1230, 1484}, ws::UVPoint{1850, 1487}, ws::UVPoint{1581, 718},  ws::UVPoint{1581, 772},
    ws::UVPoint{1581, 900},  ws::UVPoint{1269, 1040}, ws::UVPoint{1365, 1080}, ws::UVPoint{1797, 1080}};

// Independent atlas acceptance points, including the previously omitted
// glass at island edges, pointed heads, upper diamonds and curved lights.
inline constexpr std::array windhelmGlass{
    ws::UVPoint{540, 175},   ws::UVPoint{620, 175},   ws::UVPoint{576, 310},   ws::UVPoint{499, 375},
    ws::UVPoint{653, 375},   ws::UVPoint{576, 440},   ws::UVPoint{202, 125},   ws::UVPoint{65, 125},
    ws::UVPoint{343, 125},   ws::UVPoint{125, 72},    ws::UVPoint{280, 72},    ws::UVPoint{202, 1970},
    ws::UVPoint{468, 1740},  ws::UVPoint{895, 1740},  ws::UVPoint{566, 1650},  ws::UVPoint{681, 1650},
    ws::UVPoint{797, 1650},  ws::UVPoint{510, 1605},  ws::UVPoint{625, 1605},  ws::UVPoint{740, 1605},
    ws::UVPoint{855, 1605},  ws::UVPoint{460, 1557},  ws::UVPoint{567, 1557},  ws::UVPoint{682, 1557},
    ws::UVPoint{797, 1557},  ws::UVPoint{907, 1557},  ws::UVPoint{510, 1525},  ws::UVPoint{625, 1525},
    ws::UVPoint{740, 1525},  ws::UVPoint{855, 1525},  ws::UVPoint{1250, 550},  ws::UVPoint{1250, 710},
    ws::UVPoint{1235, 1020}, ws::UVPoint{1330, 1000}, ws::UVPoint{1450, 1100}, ws::UVPoint{1390, 1192},
    ws::UVPoint{1400, 575},  ws::UVPoint{1575, 665},  ws::UVPoint{1740, 820},  ws::UVPoint{1840, 1040},
    ws::UVPoint{1380, 740},  ws::UVPoint{1450, 820},  ws::UVPoint{1600, 960},  ws::UVPoint{1650, 1050},
    ws::UVPoint{1660, 1170}, ws::UVPoint{1850, 1170}};
inline constexpr std::array windhelmOpaque{
    ws::UVPoint{577, 175},  ws::UVPoint{576, 236},  ws::UVPoint{576, 375},   ws::UVPoint{499, 440},
    ws::UVPoint{460, 310},  ws::UVPoint{490, 120},  ws::UVPoint{202, 200},   ws::UVPoint{40, 125},
    ws::UVPoint{365, 125},  ws::UVPoint{510, 1557}, ws::UVPoint{625, 1557},  ws::UVPoint{740, 1557},
    ws::UVPoint{855, 1557}, ws::UVPoint{511, 1800}, ws::UVPoint{627, 1800},  ws::UVPoint{740, 1800},
    ws::UVPoint{860, 1800}, ws::UVPoint{1310, 720}, ws::UVPoint{1550, 1120}, ws::UVPoint{1770, 1170},
    ws::UVPoint{1615, 790}, ws::UVPoint{1480, 930}, ws::UVPoint{1538, 1050}, ws::UVPoint{1500, 500},
    ws::UVPoint{1900, 700}, ws::UVPoint{1955, 1170}};
