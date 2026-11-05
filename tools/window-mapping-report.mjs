import fs from 'node:fs';
import {isMain} from './lib/project.mjs';

function direction(matrix, vector) {
  return [ 0, 1, 2 ].map(row => vector.reduce((sum, x, col) => sum + matrix[row * 4 + col] * x, 0));
}
function angle(a, b) {
  const length = Math.hypot(...a) * Math.hypot(...b);
  return length ? Math.acos(Math.max(-1, Math.min(1, a.reduce((sum, x, i) => sum + x * b[i], 0) / length))) *
                      180 / Math.PI
                : null;
}
export function inspectWindowMapping(data) {
  if (data.schema !== 1 || !Array.isArray(data.interior) || !Array.isArray(data.exterior) ||
      !Array.isArray(data.placements) || data.placements.length !== data.interior.length)
    throw Error('Unsupported or incomplete Windowsill mapping snapshot');
  const pairs = [];
  const buildingOwners = data.buildingSelection?.owners ?? [];
  const entrances = data.buildingSelection?.entrances ?? [];
  const ownHosts = new Set(entrances.filter(e => e.cell === data.cell).map(e => e.host));
  let estimates = 0, invalid = 0;
  for (let i = 0; i < data.placements.length; ++i) {
    const p = data.placements[i];
    if (!p.valid) {
      ++invalid;
      continue;
    }
    if (!p.matched) {
      ++estimates;
      continue;
    }
    const inside = data.interior[i], outside = data.exterior[p.exterior];
    if (!outside || !Array.isArray(p.portal) || p.portal.length !== 16)
      throw Error(`Invalid exterior or portal for interior surface ${i}`);
    const error = angle(direction(p.portal, outside.normal), inside.normal.map(x => -x));
    pairs.push({
      interior : i,
      exterior : p.exterior,
      owner : outside.owner ?? null,
      interiorFloor : p.interiorFloor,
      exteriorFloor : p.exteriorFloor,
      interiorRow : p.interiorRow,
      exteriorRow : p.exteriorRow,
      cost : p.cost,
      orientationErrorDegrees : error,
      model : outside.model ?? null,
      shape : outside.shape ?? null
    });
  }
  return {
    cell : data.cell,
    algorithm : data.algorithm,
    interiorSurfaces : data.interior.length,
    exteriorSurfaces : data.exterior.length,
    paired : pairs.length,
    estimates,
    invalid,
    buildingOwners,
    foreignEntranceHosts : [...new Set(entrances.filter(e => e.host && e.cell && e.cell !== data.cell &&
                                                            !ownHosts.has(e.host)).map(e => e.host))],
    sharedEntranceHosts : [...new Set(entrances.filter(e => e.host && e.cell && e.cell !== data.cell &&
                                                           ownHosts.has(e.host)).map(e => e.host))],
    foreignBuildingPairs : buildingOwners.length ? pairs.filter(p => !buildingOwners.includes(p.owner)) : [],
    entranceFit : data.entranceFit ?? null,
    interiorLevels : data.interiorHierarchy?.levels ?? [],
    exteriorLevels : data.exteriorHierarchy?.levels ?? [],
    crossFloorPairs : pairs.filter(p => p.interiorFloor !== p.exteriorFloor),
    reversedOrTiltedPairs :
        pairs.filter(p => p.orientationErrorDegrees === null || p.orientationErrorDegrees > 10),
    pairs
  };
}
if (isMain(import.meta.url)) {
  if (process.argv.length !== 3)
    throw Error('Usage: window-mapping-report.mjs <Windowsill-mapping-CELL.json>');
  console.log(
      JSON.stringify(inspectWindowMapping(JSON.parse(fs.readFileSync(process.argv[2], 'utf8'))), null, 2));
}
