// Print the legacy polygon profiles for comparison with later authored masks.
import {createProfileWriter} from './lib/aperture-writer.mjs';
import {writeArchitectureProfiles} from './lib/aperture-profiles.mjs';
import {isMain} from './lib/project.mjs';

export function generateApertures() {
  const writer = createProfileWriter();
  writeArchitectureProfiles(writer);
  return writer.serialize();
}
if (isMain(import.meta.url))
  process.stdout.write(generateApertures());
