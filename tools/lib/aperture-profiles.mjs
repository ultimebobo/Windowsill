function addFarmhouse(writer) {
  const {section, polygon, rect, diamond, clippedPolygon, blankLine} = writer;
  section('farmhouse/farmwindowinterior01', 1024);
  for (const [x0, x1] of [[ 35, 159 ], [ 194, 318 ], [ 353, 476 ], [ 554, 680 ], [ 717, 839 ], [ 874, 994 ]])
    for (const [y0, y1] of [[ 35, 200 ], [ 233, 400 ], [ 477, 641 ], [ 677, 843 ]])
      rect(x0, y0, x1, y1);
  blankLine();
}
function addRiften(writer) {
  const {section, polygon, rect, diamond, clippedPolygon, blankLine} = writer;
  section('riften/riftenwindows02', 1024);
  // The circular pane is split by an opaque cross; the center-left atlas rectangle is glass only.
  polygon([ [ 20, 130 ], [ 45, 80 ], [ 85, 40 ], [ 128, 20 ], [ 128, 130 ] ]);
  polygon([ [ 177, 20 ], [ 220, 43 ], [ 263, 83 ], [ 285, 130 ], [ 177, 130 ] ]);
  polygon([ [ 20, 180 ], [ 128, 180 ], [ 128, 285 ], [ 83, 263 ], [ 43, 220 ] ]);
  polygon([ [ 177, 180 ], [ 285, 180 ], [ 264, 220 ], [ 221, 262 ], [ 177, 285 ] ]);
  rect(4, 314, 301, 707);
  for (const [x0, x1] of [[ 379, 643 ], [ 692, 946 ]])
    for (const [y0, y1] of [[ 14, 328 ], [ 387, 701 ]])
      rect(x0, y0, x1, y1);
  for (const [x0, x1] of [[ 53, 190 ], [ 220, 389 ], [ 421, 588 ], [ 625, 794 ], [ 834, 968 ]])
    rect(x0, 778, x1, 965);
  blankLine();
}
function addWhiterun(writer) {
  const {section, polygon, rect, diamond, clippedPolygon, blankLine} = writer;
  section('whiterun/wrwindows01', 2048);
  // Conservative cutouts leave the bevelled edges and lattice in the original draw.
  for (const [x0, x1] of [[ 105, 147 ], [ 174, 218 ]])
    rect(x0, 211, x1, 786);
  polygon([ [ 106, 170 ], [ 146, 170 ], [ 146, 98 ] ]);
  polygon([ [ 175, 98 ], [ 175, 170 ], [ 215, 170 ] ]);
  polygon([ [ 105, 826 ], [ 147, 826 ], [ 147, 895 ] ]);
  polygon([ [ 175, 826 ], [ 218, 826 ], [ 175, 895 ] ]);
  for (const [x0, x1] of [[ 425, 462 ], [ 496, 534 ]])
    rect(x0, 212, x1, 532);
  polygon([ [ 425, 170 ], [ 462, 170 ], [ 462, 104 ] ]);
  polygon([ [ 497, 103 ], [ 497, 170 ], [ 534, 170 ] ]);
  polygon([ [ 426, 566 ], [ 462, 566 ], [ 462, 628 ] ]);
  polygon([ [ 497, 566 ], [ 534, 566 ], [ 497, 628 ] ]);
  for (const [y0, y1] of [[ 106, 171 ], [ 214, 275 ], [ 422, 490 ], [ 534, 591 ], [ 743, 814 ], [ 855, 916 ]])
    rect(828, y0, 945, y1);
  for (const [y0, y1] of [[ 213, 945 ], [ 984, 1810 ]]) {
    rect(1134, y0, 1167, y1);
    rect(1203, y0, 1235, y1);
  }
  polygon([ [ 1134, 171 ], [ 1167, 171 ], [ 1167, 113 ] ]);
  polygon([ [ 1203, 113 ], [ 1203, 171 ], [ 1235, 171 ] ]);
  // The right-hand lattice has a 150 x 200 repeat, with alternate rows
  // displaced by half a repeat. A 231px pitch cuts across the painted metal.
  const latticeDiamond = (x, y) => {
    clippedPolygon([ [ x, y - 63 ], [ x + 48, y ], [ x, y + 63 ], [ x - 48, y ] ], [ 1379, 0, 2034, 2048 ]);
  };
  for (let row = 0; row < 10; row++)
    for (let col = 0; col < 4; col++)
      latticeDiamond(1483 + col * 150, 120 + row * 200);
  for (let row = 0; row < 9; row++)
    for (let col = 0; col < 5; col++)
      latticeDiamond(1408 + col * 150, 220 + row * 200);
  blankLine();
}
function addWindhelm(writer) {
  const {section, polygon, rect, diamond, clippedPolygon, blankLine} = writer;
  section('windhelm/whwindowmaps', 2048);
  // Extend the repeat beyond the island before clipping. This includes partial
  // edge and end panes rather than selecting only complete central diamonds.
  const clippedDiamond = (x, y, rx, ry, bounds) =>
      clippedPolygon([ [ x, y - ry ], [ x + rx, y ], [ x, y + ry ], [ x - rx, y ] ], bounds);
  for (let row = -1; row <= 12; row++) {
    for (const x of [48, 202, 356])
      clippedDiamond(x, 125 + row * 154, 62, 62, [ 58, 68, 350, 1978 ]);
    for (const x of [125, 280])
      clippedDiamond(x, 202 + row * 154, 62, 62, [ 58, 68, 350, 1978 ]);
  }
  // Shared small arch used by WHIntInn01 (Candlehearth Hall) and other kits.
  // The opaque horizontal/vertical cross separates the two curved top lights
  // from the staggered lower lattice. Keep all bevels outside the cutouts.
  polygon(
      [ [ 487, 214 ], [ 497, 182 ], [ 513, 154 ], [ 534, 132 ], [ 558, 118 ], [ 566, 117 ], [ 566, 214 ] ]);
  polygon([ [ 590, 117 ], [ 610, 126 ], [ 635, 147 ], [ 655, 176 ], [ 669, 214 ], [ 590, 214 ] ]);
  for (const [x, y] of [[ 576, 310 ], [ 499, 375 ], [ 653, 375 ], [ 576, 440 ], [ 499, 505 ], [ 653, 505 ],
                        [ 499, 245 ], [ 653, 245 ]])
    clippedPolygon([ [ x, y - 53 ], [ x + 63, y ], [ x, y + 53 ], [ x - 63, y ] ], [ 478, 258, 679, 531 ]);
  diamond(1348, 232, 91, 109);
  // Tall pointed lights: both edge lights, complete pointed heads, the diamonds
  // above them and the clipped top/side lights all belong to the same layout.
  polygon([ [ 452, 1642 ], [ 497, 1682 ], [ 497, 1974 ], [ 452, 1974 ] ]);
  for (const [left, center, right] of [[ 524, 566, 615 ], [ 638, 681, 726 ], [ 753, 797, 844 ]])
    polygon([ [ left, 1675 ], [ center, 1634 ], [ right, 1675 ], [ right, 1974 ], [ left, 1974 ] ]);
  polygon([ [ 876, 1682 ], [ 918, 1642 ], [ 918, 1974 ], [ 876, 1974 ] ]);
  for (const x of [510, 625, 740, 855]) {
    diamond(x, 1605, 37, 37);
    clippedDiamond(x, 1511, 36, 33, [ 452, 1516, 918, 1974 ]);
  }
  for (const x of [452, 567, 682, 797, 912])
    clippedDiamond(x, 1557, 24, 24, [ 452, 1516, 918, 1974 ]);
  // Large quarter-circle island. Each curved light is a separate polygon;
  // radial/curved leading and the opaque cross stay in the original draw.
  polygon([ [ 1225, 488 ], [ 1298, 496 ], [ 1298, 607 ], [ 1225, 592 ] ]);
  polygon([ [ 1225, 627 ], [ 1298, 643 ], [ 1298, 815 ], [ 1225, 800 ] ]);
  polygon([ [ 1225, 839 ], [ 1248, 846 ], [ 1248, 1159 ], [ 1225, 1183 ] ]);
  polygon([
    [ 1270, 854 ], [ 1319, 869 ], [ 1368, 892 ], [ 1410, 920 ], [ 1447, 955 ], [ 1479, 994 ], [ 1506, 1037 ],
    [ 1526, 1085 ], [ 1542, 1158 ], [ 1270, 1158 ]
  ]);
  polygon([ [ 1272, 1184 ], [ 1545, 1184 ], [ 1545, 1200 ], [ 1255, 1200 ] ]);
  polygon([
    [ 1331, 502 ], [ 1374, 512 ], [ 1420, 525 ], [ 1469, 542 ], [ 1510, 560 ], [ 1455, 677 ], [ 1414, 658 ],
    [ 1371, 643 ], [ 1331, 631 ]
  ]);
  polygon([
    [ 1550, 571 ], [ 1595, 597 ], [ 1636, 628 ], [ 1673, 659 ], [ 1694, 682 ], [ 1608, 770 ], [ 1570, 737 ],
    [ 1534, 711 ], [ 1485, 688 ]
  ]);
  polygon([
    [ 1718, 704 ], [ 1751, 743 ], [ 1785, 784 ], [ 1818, 828 ], [ 1848, 875 ], [ 1733, 939 ], [ 1713, 896 ],
    [ 1688, 857 ], [ 1655, 818 ], [ 1630, 796 ]
  ]);
  polygon([
    [ 1866, 896 ], [ 1888, 949 ], [ 1908, 1006 ], [ 1922, 1062 ], [ 1930, 1103 ], [ 1778, 1103 ],
    [ 1770, 1056 ], [ 1757, 1007 ], [ 1743, 956 ]
  ]);
  polygon([
    [ 1331, 650 ], [ 1374, 663 ], [ 1418, 679 ], [ 1460, 699 ], [ 1497, 720 ], [ 1534, 745 ], [ 1588, 793 ],
    [ 1482, 914 ], [ 1450, 891 ], [ 1412, 870 ], [ 1371, 850 ], [ 1331, 837 ]
  ]);
  polygon([
    [ 1618, 821 ], [ 1650, 856 ], [ 1680, 896 ], [ 1705, 939 ], [ 1725, 987 ], [ 1741, 1039 ], [ 1751, 1102 ],
    [ 1575, 1102 ], [ 1563, 1055 ], [ 1545, 1010 ], [ 1523, 971 ], [ 1500, 940 ]
  ]);
  polygon([ [ 1582, 1140 ], [ 1755, 1140 ], [ 1755, 1200 ], [ 1582, 1200 ] ]);
  polygon([ [ 1791, 1140 ], [ 1933, 1140 ], [ 1933, 1200 ], [ 1791, 1200 ] ]);
  blankLine();
}
function addSolitude(writer) {
  const {section, polygon, rect, diamond, clippedPolygon, blankLine} = writer;
  section('solitude/swindow03', 2048);
  // Blue Palace / large Solitude interior kit. These are glass islands, not the
  // stone strips at the left of the atlas. Preserve the bars and curved tracery.
  // The two small pointed windows share a layout separated by 800 texels.
  const smallLights = [
    [ [ 542, 768 ], [ 549, 746 ], [ 566, 723 ], [ 580, 713 ], [ 596, 726 ], [ 608, 751 ], [ 611, 768 ] ],
    [ [ 631, 768 ], [ 638, 745 ], [ 652, 726 ], [ 666, 716 ], [ 680, 730 ], [ 691, 752 ], [ 694, 768 ] ],
    [ [ 723, 768 ], [ 730, 746 ], [ 745, 726 ], [ 757, 716 ], [ 772, 730 ], [ 784, 754 ], [ 785, 768 ] ],
    [ [ 807, 768 ], [ 815, 745 ], [ 830, 726 ], [ 842, 716 ], [ 857, 730 ], [ 868, 751 ], [ 871, 768 ] ],
    // Curving central tracery: each side of each branch stays a separate light.
    [ [ 631, 890 ], [ 653, 890 ], [ 650, 907 ], [ 642, 923 ], [ 631, 933 ] ],
    [ [ 671, 890 ], [ 694, 890 ], [ 694, 964 ], [ 658, 964 ], [ 658, 945 ], [ 667, 928 ], [ 672, 910 ] ],
    [
      [ 723, 890 ], [ 746, 890 ], [ 748, 910 ], [ 756, 928 ], [ 769, 941 ], [ 781, 947 ], [ 785, 947 ],
      [ 785, 964 ], [ 723, 964 ]
    ],
    [ [ 765, 890 ], [ 785, 890 ], [ 785, 927 ], [ 773, 915 ] ],
    [ [ 631, 988 ], [ 641, 988 ], [ 660, 1001 ], [ 678, 1019 ], [ 689, 1040 ], [ 694, 1062 ], [ 631, 1062 ] ],
    [ [ 663, 988 ], [ 694, 988 ], [ 694, 1014 ], [ 681, 1001 ] ],
    [ [ 723, 988 ], [ 757, 988 ], [ 741, 1000 ], [ 723, 1015 ] ],
    [ [ 779, 988 ], [ 785, 988 ], [ 785, 1062 ], [ 723, 1062 ], [ 728, 1039 ], [ 740, 1017 ], [ 759, 999 ] ],
    // Colored crest and its surrounding glass; lead outlines stay original.
    [
      [ 659, 680 ], [ 649, 663 ], [ 649, 647 ], [ 657, 634 ], [ 665, 650 ], [ 677, 663 ], [ 690, 674 ],
      [ 676, 685 ]
    ],
    [
      [ 727, 674 ], [ 743, 661 ], [ 751, 646 ], [ 758, 634 ], [ 768, 648 ], [ 767, 663 ], [ 757, 680 ],
      [ 741, 685 ]
    ],
    [ [ 681, 641 ], [ 688, 633 ], [ 704, 633 ], [ 717, 641 ], [ 709, 652 ], [ 698, 658 ] ],
    [ [ 681, 612 ], [ 707, 590 ], [ 731, 613 ] ],
    [ [ 553, 704 ], [ 579, 674 ], [ 600, 660 ], [ 611, 658 ], [ 605, 677 ], [ 613, 692 ], [ 583, 692 ] ],
    [ [ 805, 692 ], [ 814, 677 ], [ 809, 657 ], [ 827, 668 ], [ 847, 688 ], [ 864, 704 ], [ 835, 693 ] ]
  ];
  for (const dy of [0, 800]) {
    for (const [x0, x1] of [[ 542, 611 ], [ 631, 694 ], [ 723, 785 ], [ 807, 871 ]])
      for (const [y0, y1] of [[ 790, 868 ], [ 1086, 1156 ]])
        rect(x0, y0 + dy, x1, y1 + dy);
    for (const [x0, x1] of [[ 542, 611 ], [ 807, 871 ]])
      for (const [y0, y1] of [[ 890, 964 ], [ 988, 1062 ]])
        rect(x0, y0 + dy, x1, y1 + dy);
    for (const points of smallLights)
      polygon(points.map(([ x, y ]) => [x, y + dy]));
  }
  // Unframed upper island shares the same four-column tracery, offset in UVs.
  for (const [x0, x1] of [[ 979, 1049 ], [ 1068, 1131 ], [ 1160, 1222 ], [ 1244, 1308 ]])
    for (const [y0, y1] of [[ 286, 364 ], [ 582, 658 ]])
      rect(x0, y0, x1, y1);
  for (const [x0, x1] of [[ 979, 1049 ], [ 1244, 1308 ]])
    for (const [y0, y1] of [[ 386, 460 ], [ 484, 558 ]])
      rect(x0, y0, x1, y1);
  for (const points of smallLights)
    polygon(points.map(([ x, y ]) => [x + 437, y - 504]));
  // Great window: eight tall lights, their curved heads and upper medallions.
  for (const dx of [0, 192, 432, 624]) {
    for (const [x0, x1] of [[ 1203, 1260 ], [ 1278, 1335 ]]) {
      rect(x0 + dx, 1338, x1 + dx, 1474);
      rect(x0 + dx, 1502, x1 + dx, 1718);
    }
    polygon([
      [ 1203 + dx, 1172 ], [ 1223 + dx, 1180 ], [ 1241 + dx, 1183 ], [ 1254 + dx, 1178 ], [ 1260 + dx, 1175 ],
      [ 1260 + dx, 1246 ], [ 1248 + dx, 1277 ], [ 1231 + dx, 1304 ], [ 1217 + dx, 1281 ], [ 1203 + dx, 1248 ]
    ]);
    polygon([
      [ 1278 + dx, 1175 ], [ 1296 + dx, 1183 ], [ 1313 + dx, 1180 ], [ 1335 + dx, 1172 ], [ 1335 + dx, 1248 ],
      [ 1322 + dx, 1281 ], [ 1306 + dx, 1304 ], [ 1291 + dx, 1277 ], [ 1278 + dx, 1246 ]
    ]);
    polygon([ [ 1210 + dx, 1310 ], [ 1220 + dx, 1310 ], [ 1210 + dx, 1293 ] ]);
    polygon([ [ 1270 + dx, 1280 ], [ 1287 + dx, 1308 ], [ 1252 + dx, 1308 ] ]);
    polygon([ [ 1320 + dx, 1310 ], [ 1333 + dx, 1293 ], [ 1333 + dx, 1310 ] ]);
    // Colored diamond centers and the lower petal beneath each one.
    diamond(1269 + dx, 1083, 23, 23);
    polygon([
      [ 1253 + dx, 1130 ], [ 1269 + dx, 1118 ], [ 1285 + dx, 1130 ], [ 1295 + dx, 1145 ], [ 1287 + dx, 1155 ],
      [ 1269 + dx, 1160 ], [ 1251 + dx, 1155 ], [ 1243 + dx, 1145 ]
    ]);
    polygon([
      [ 1206 + dx, 1128 ], [ 1211 + dx, 1099 ], [ 1222 + dx, 1068 ], [ 1231 + dx, 1052 ], [ 1240 + dx, 1057 ],
      [ 1233 + dx, 1079 ], [ 1237 + dx, 1100 ], [ 1224 + dx, 1115 ]
    ]);
    polygon([
      [ 1300 + dx, 1057 ], [ 1309 + dx, 1052 ], [ 1320 + dx, 1068 ], [ 1330 + dx, 1099 ], [ 1333 + dx, 1128 ],
      [ 1315 + dx, 1115 ], [ 1302 + dx, 1100 ], [ 1306 + dx, 1079 ]
    ]);
  }
  for (const x of [1365, 1797]) {
    diamond(x, 943, 25, 25);
    polygon([ [ x - 18, 900 ], [ x, 882 ], [ x + 18, 900 ], [ x, 918 ] ]);
    polygon([ [ x - 18, 982 ], [ x, 967 ], [ x + 18, 982 ], [ x + 9, 994 ], [ x - 9, 994 ] ]);
  }
  // Rose window colored petals, with an opaque vertical/horizontal cross.
  rect(1504, 731, 1558, 763);
  rect(1606, 731, 1662, 763);
  polygon([ [ 1512, 699 ], [ 1523, 680 ], [ 1537, 666 ], [ 1558, 704 ], [ 1520, 704 ] ]);
  polygon([ [ 1606, 704 ], [ 1628, 666 ], [ 1642, 680 ], [ 1654, 699 ], [ 1646, 704 ] ]);
  polygon([ [ 1512, 795 ], [ 1520, 787 ], [ 1558, 787 ], [ 1537, 825 ], [ 1523, 812 ] ]);
  polygon([ [ 1606, 787 ], [ 1646, 787 ], [ 1654, 795 ], [ 1642, 812 ], [ 1628, 825 ] ]);
  rect(1573, 665, 1589, 706);
  rect(1573, 789, 1589, 830);
  rect(1573, 732, 1589, 761);
  blankLine();
}

export function writeArchitectureProfiles(writer) {
  addFarmhouse(writer);
  addRiften(writer);
  addWhiterun(writer);
  addWindhelm(writer);
  addSolitude(writer);
}
