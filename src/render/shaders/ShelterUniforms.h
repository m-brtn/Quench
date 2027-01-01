#ifndef QUENCH_RENDER_SHELTER_UNIFORMS_H
#define QUENCH_RENDER_SHELTER_UNIFORMS_H

// The field of shares around headlands, islands and walls (docs/water.md, "Shelter"; water::ShelterField) as the water
// and the rays read it (WaterShelter.hlsli), filled by src/render/Water.cpp. Its squares are the layers of one
// texture: in one half the maps that show, in the other those they come from.

#include "quench/Shared.h"
#include "quench/WaterField.h"

QUENCH_SHARED_BEGIN

struct QUENCH_ALIGN16 WaterShelterUniforms {
    // x: squares of the maps that show (0: no field, nothing is read), y: of those they come from (0: the open sea),
    // z: how much the first show (0..1), w: 1 to 5 to paint the field (ShelterField::paint)
    float4 state;
    float4 layers; // x: the first layer of the maps that show, y: of those they come from
    float4 bands;  // per cascade: its share of the open sea's variance
    // Per layer: xy: its square's centre (world xz, m), z: 1 / its side (1/m)
    float4 places[2 * QUENCH_WATER_SHELTER_MAPS];
};

QUENCH_SHARED_END

#endif
