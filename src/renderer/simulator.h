#ifndef SIMULATOR_H
#define SIMULATOR_H

#include "renderer/vulkan/vstructs.h"

void SimulateFluidStep(FluidSimulation* fsim);

void InitializeSimulation();

void UpdateSimulation();

void StepSimulation();

void ClearSimulation();

void ConfigureSimulation(size_t w, size_t h, size_t l, float dt);

void RestartSimulation();

size_t NumForces();

FluidForce* ForceReference(size_t index);

char** ForceNameReference(size_t index);

size_t NumSources();

FluidSource* SourceReference(size_t index);

char** SourceNameReference(size_t index);

void SubmitForce(FluidForce force, const char* name);

void SubmitSource(FluidSource source, const char* name);

#endif
