// Minimum detector coverage on independently finalized aperture labels.
// Game textures are supplied locally. Keep these tolerances and texture identities
// out of the detector so it can classify any replacement texture.
export const reviewedApertureCoverage = new Map([
  // Finalized full-height tracery, including its outer arch and narrow dark framing.
  ['221e9ea421c2f82164e617203b4c66a1982aa2c6bf407389cdf7e3155ed711f5',
   {iou : .94, precision : .975, recall : .96, darkFrameCoverage : .995, cleanTopology : true}],
  // First city atlas with its winning glow map.
  ['df49f6c0bcf449bbb25f76eb8d090c44de1aab026f25367d291776b0943ff185',
   {iou : .83, precision : .91, recall : .88,
    glowSHA256 : 'af0b00f9a595e533fe7e5ce4d64d02ac6e55597b17f04f31b3940d38cb84bdde'}],
  // Second city atlas with its matching glow map.
  ['2df1bd7e4d9a0b777bba2b2d75ccfd63dd1345801dc189331710332c7109f7a7',
   {iou : .92, precision : .96, recall : .94,
    glowSHA256 : '3c66e40cdfa24e2c8f3069f7d6a27c94cf71adc97d882487a7648162b4b48fbd'}],
  // Tall pane atlas with its winning environment mask.
  ['7336033ae3ab79c79c7e177dd9704d7005d1ea6246c90ced32da3861e3d0eaff',
   {iou : .977, precision : .983, recall : .988}],
  // Interior farmhouse atlas with its winning material mask.
  ['3d367e8240ed5fe35e9e8a6b348ff694926d09ef10b9b43cfd59af25229c6e7c',
   {iou : .89, precision : .94, recall : .93,
    materialMaskSHA256 : '02bb18051ffa431914c33cae8c06f6d7c5f94f20386ea1a9ef1a2179afe2c96e'}],
  // Finalized rectangular panes with shaded margins and feathered emission.
  // Straight contour fitting prioritizes opaque rails while retaining every inner corner.
  ['79ab4962b6c4effb99c6f4090d96bc5858891492bba4752329ee871e7fb57e99',
   {iou : .95, precision : .995, recall : .95, paneCornerCoverage : .98, paneRailCoverage : .99,
    cleanTopology : true}],
  // Finalized circular stained glass, including its thin opaque leading.
  ['9ae118e9d2e6d2721f5b74fd0a79c1fa333d643db5ee05f9c16dfc0def9fbb2b',
   {iou : .93, precision : .98, recall : .95, cleanTopology : true}],
  // Finalized arched panes separated by a textured structural frame.
  ['66397390060b6ddd12aaabefd7992f39058a0b057dbc1b28263daac7c42849ef',
   {iou : .85, precision : .9, recall : .93, cleanTopology : true}]
]);
