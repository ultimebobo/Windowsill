// Verify independent validation references, contour measurements, and strict coverage acceptance.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import {
  apertureReferences,
  apertureAcceptance,
  boundaryLength,
  vanillaApertureAcceptance,
  requiredMissingReferences
} from '../tools/validate-apertures.mjs';
import {projectRoot} from '../tools/lib/project.mjs';
import {sections, scope} from '../tools/aperture-editor/model.mjs';

test('validation includes every unscoped shipped identity and every finalized fixture', () => {
  const profiles = fs.readFileSync(path.join(projectRoot, 'config/Windowsill.apertures'), 'utf8');
  const fixtures = path.join(projectRoot, 'tests/fixtures/apertures');
  const references = apertureReferences(profiles, fixtures);
  const general =
      sections(profiles).filter(section => !scope(section.text).model && !scope(section.text).shape);
  assert.deepEqual(
      references.filter(reference => reference.kind === 'shipped').map(reference => reference.diffuseSHA256),
      general.map(section => section.diffuseSHA256));
  assert.equal(references.filter(reference => reference.kind === 'fixture').length,
               fs.readdirSync(fixtures).filter(name => name.endsWith('.expected.json')).length);
  assert(references.every(reference => /^[a-f0-9]{64}$/.test(reference.diffuseSHA256)));
});

test('coverage acceptance fails missing glass and false glass independently', () => {
  assert(apertureAcceptance({iou : .99, precision : .99, recall : .99}, true).passed);
  assert(!apertureAcceptance({iou : .94, precision : .99, recall : .94}, true).passed);
  assert(!apertureAcceptance({iou : .99, precision : .97, recall : .99}, true).passed);
  assert(!apertureAcceptance({iou : .99, precision : .99, recall : .96}, true).passed);
  assert(apertureAcceptance({iou : 0, precision : 0, recall : 1, falseGlass : 0}, false).passed);
  assert(!apertureAcceptance({falseGlass : 1}, false).passed);
});

test('contour length distinguishes ragged boundaries with similar area', () => {
  const width = 64, height = 64, straight = new Uint8Array(width * height), ragged = straight.slice();
  for (let y = 8; y < 56; ++y) {
    straight.fill(255, y * width + 16, y * width + 48);
    ragged.fill(255, y * width + 16 + y % 2, y * width + 48 + y % 2);
  }
  assert.equal(straight.filter(Boolean).length, ragged.filter(Boolean).length);
  assert(boundaryLength(ragged, width, height) > boundaryLength(straight, width, height) * 1.4);
});

test('every vanilla texture must exceed ninety percent without accepting all-glass or all-opaque shortcuts',
     () => {
       assert(!vanillaApertureAcceptance({iou : .9}, true, 1000).passed);
       assert(vanillaApertureAcceptance({iou : .9001}, true, 1000).passed);
       assert(!vanillaApertureAcceptance({iou : 0, missedGlass : 300}, true, 1000).passed);
       assert(!vanillaApertureAcceptance({iou : .3, falseGlass : 700}, true, 1000).passed);
       assert(vanillaApertureAcceptance({falseGlass : 1}, false, 1000).passed);
       assert(!vanillaApertureAcceptance({falseGlass : 100}, false, 1000).passed);
       assert(!vanillaApertureAcceptance({falseGlass : 1000}, false, 1000).passed);
     });

test('an unavailable alternate identity does not hide a missing vanilla texture or held-out fixture', () => {
  const alternate = {texture : 'textures/window.dds', kind : 'shipped', diffuseSHA256 : 'alternate'};
  const absent = {texture : 'textures/missing.dds', kind : 'shipped', diffuseSHA256 : 'absent'};
  const fixture = {texture : 'textures/window.dds', kind : 'fixture', diffuseSHA256 : 'heldout'};
  const results = [ {texture : 'textures/window.dds', kind : 'shipped', diffuseSHA256 : 'installed'} ];
  assert.deepEqual(requiredMissingReferences([ alternate, absent, fixture ], results), [ absent, fixture ]);
});
