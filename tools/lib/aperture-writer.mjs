// Serializes independently authored UV cutouts; reads no game assets.
// Create a writer for legacy polygons used in offline comparisons.
export function createProfileWriter() {
  const lines = [
    '; Windowsill glass aperture profiles. Coordinates are pixels in Size x Size UV space.',
    '; Masks are generated in memory. These polygons contain no game texture data.',
    '; Optional Model and Shape keys restrict a profile to an exact model/shape.',
    '; Add DiffuseSHA256 from the original DDS before using a polygon profile in game.',
    '; Use GlassOnly=1 only for verified geometry that contains glass and no opaque structure.', ''
  ];
  // Start a legacy texture section with its polygon coordinate scale.
  const section = (texture, size) => lines.push(`[textures/architecture/${texture}.dds]`, `Size=${size}`);
  // Write a polygon with rounded pixel coordinates.
  const polygon = points =>
      lines.push('Polygon=' + points.map(p => p.map(v => Math.round(v * 100) / 100).join(',')).join(' '));
  // Write a rectangular glass region.
  const rect = (x0, y0, x1, y1) => polygon([ [ x0, y0 ], [ x1, y0 ], [ x1, y1 ], [ x0, y1 ] ]);
  // Write a diamond-shaped glass region.
  const diamond = (x, y, rx, ry) => polygon([ [ x, y - ry ], [ x + rx, y ], [ x, y + ry ], [ x - rx, y ] ]);
  // Clip any convex pane to its atlas island; repeated patterns must never spill
  // onto adjacent frames or unrelated material regions.
  const clippedPolygon = (points, bounds) => {
    for (const [axis, edge, sign] of [[ 0, bounds[0], 1 ], [ 1, bounds[1], 1 ], [ 0, bounds[2], -1 ],
                                      [ 1, bounds[3], -1 ]]) {
      const clipped = [];
      for (let i = 0; i < points.length; i++) {
        const a = points[i], b = points[(i + 1) % points.length], inside = p => (p[axis] - edge) * sign >= 0;
        if (inside(a))
          clipped.push(a);
        if (inside(a) !== inside(b)) {
          const t = (edge - a[axis]) / (b[axis] - a[axis]);
          clipped.push(a.map((v, k) => v + (b[k] - v) * t));
        }
      }
      points = clipped;
    }
    if (points.length >= 3)
      polygon(points);
  };

  return {
    section,
    polygon,
    rect,
    diamond,
    clippedPolygon,
    // Separate neighboring texture sections.
    blankLine() {
      lines.push('');
    },
    // Return the complete legacy profile text.
    serialize() {
      return lines.join('\n').trimEnd() + '\n';
    }
  };
}
