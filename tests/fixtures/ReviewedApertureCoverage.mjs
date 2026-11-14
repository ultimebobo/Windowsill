// Minimum detector coverage on the finalized Nolvus aperture labels.
// The labels and game textures are supplied locally. Keep these tolerances
// out of the detector so it can classify any replacement texture.
export const reviewedApertureCoverage = new Map([
  // Riton Solitude SWindow01 with the winning DynDOLOD glow map.
  ['df49f6c0bcf449bbb25f76eb8d090c44de1aab026f25367d291776b0943ff185',
   {iou : .83, precision : .91, recall : .88,
    glowSHA256 : 'af0b00f9a595e533fe7e5ce4d64d02ac6e55597b17f04f31b3940d38cb84bdde'}],
  // Riton Solitude SWindow02 with its matching glow map.
  ['2df1bd7e4d9a0b777bba2b2d75ccfd63dd1345801dc189331710332c7109f7a7',
   {iou : .92, precision : .96, recall : .94,
    glowSHA256 : '3c66e40cdfa24e2c8f3069f7d6a27c94cf71adc97d882487a7648162b4b48fbd'}],
  // Skyland WinterholdWindow02 with the winning DynDOLOD environment mask.
  ['7336033ae3ab79c79c7e177dd9704d7005d1ea6246c90ced32da3861e3d0eaff',
   {iou : .977, precision : .983, recall : .988}],
  // Skyland FarmWindowInterior01 with the winning DynDOLOD material mask.
  ['3d367e8240ed5fe35e9e8a6b348ff694926d09ef10b9b43cfd59af25229c6e7c',
   {iou : .89, precision : .94, recall : .93,
    materialMaskSHA256 : '02bb18051ffa431914c33cae8c06f6d7c5f94f20386ea1a9ef1a2179afe2c96e'}]
]);
