#pragma once

#include "Assets/ModelFile.hpp"

namespace Raven
{
	// Finishes a decoded mesh's LODs (docs/CrowdsDesign.md, CR2): at most RAVEN_MESH_LODS with the full mesh.
	// - The LODs the artist made stay as they are, each with how far it strays from the full mesh.
	// - A mesh without any gets the engine's: each half to a third of the triangles of the one before, down to about a
	//   hundred, or none for a mesh too simple to gain. A character's leave out triangles no one outside it can see.
	//   They use the full mesh's own vertices.
	// - The model's setting may switch LODs off, or say where each begins.
	// The vertices are put in the order that gives each LOD the first of them, and the triangles in the order the GPU reads
	// fastest; what the full mesh draws does not change.
	RAVEN_API void BuildMeshLods(ModelMesh& mesh, const LodSettings& settings = {});
}
