#pragma once

#include "StaticMesh.h"

#include <span>
#include <vector>

// Turns the triangles of a mesh, as a file stores them, into the form the GPU draws fastest.
// The work is done once per mesh. Nothing here changes what a mesh looks like from close by.
namespace Lynx
{
    // Puts the triangles and the vertices of a submesh into a better order:
    // - Vertices that are exactly alike become one.
    // - Triangles that share vertices follow each other, so the GPU transforms a vertex once and
    //   finds it again for the next triangles instead of transforming it anew.
    // - Among orders that are equally good for that, the one is taken that draws the outside of the
    //   mesh first, so fewer pixels are shaded that end up hidden.
    // - Vertices are stored in the order the triangles use them, so drawing reads memory front to back.
    void OptimizeDrawOrder(std::vector<Vertex>& vertices, std::vector<uint32_t>& indices);

    // Makes the coarser levels of detail of a submesh, each with about half the triangles of the one
    // before. Their indices are added behind those that are there, and every level uses the vertices as
    // they are, so a level costs indices only.
    // Returns all levels, the given triangles first. A mesh too small to gain from more keeps that one.
    //
    // This is not for leaves and needles: making those simpler merges and flattens them away, each too
    // small to count as an error, and the crown of a tree gets visibly barer with every level (measured
    // on the Trees benchmark, with and without meshopt_SimplifyPrune). Foliage gets its levels from
    // BuildFoliageLods instead.
    //
    // A surface with cut-outs that is no foliage, a few large pieces like a sail or the moss on a
    // trunk, is made simpler like any other, with keepsTextureInPlace: its shape is in its texture, so
    // a vertex may not move across it. Without levels, the moss and stubs of one Megascans alder
    // were 4,500 to 19,500 triangles however far away it stood, most of what a wood of them drew.
    std::vector<MeshLod> BuildLods(std::span<const Vertex> vertices, std::vector<uint32_t>& indices, bool keepsTextureInPlace);

    // What a vertex of foliage knows about its leaf before it is packed, see LeafVertex.
    struct Leaf
    {
        glm::vec3 Centre{ 0.0f };

        // The level of detail from which on the vertex moves away from the centre, and the level the
        // leaf is last drawn in.
        float FirstLevel = 0.0f;
        float LastLevel = 0.0f;
    };

    struct Foliage
    {
        // Empty if the submesh is not foliage: not made of enough separate pieces.
        std::vector<MeshLod> Lods;

        // One per vertex.
        std::vector<Leaf> Leaves;

        // The size of an average leaf, in the mesh's units.
        float LeafSize = 0.0f;
    };

    // The levels of detail of foliage: a submesh made of many pieces that hang together with nothing
    // else, which are leaves, needles, twigs or blades of grass.
    //
    // A coarser level draws fewer leaves and draws them larger, so that the crown covers what it covered
    // before ("Stochastic Pruning", Cook and Halstead, Pixar 2007). Every level keeps half the leaves of
    // the one before, chosen at random. The leaves are stored in the order of the last level they are
    // drawn in, so a level is the first part of the list of triangles and costs nothing to store.
    // A vertex shader grows the leaves that are left about their centres, which is why every vertex gets
    // the centre of its leaf.
    //
    // Pieces are not all of one size: a twig has needles and a stem. A piece much larger than the usual
    // leaf is left alone at first. It joins in at the level where the leaves have grown to its size, and
    // from there on it is thinned out and grown like them. So nothing is drawn in every level for good.
    //
    // Reorders the triangles and the vertices.
    Foliage BuildFoliageLods(std::vector<Vertex>& vertices, std::vector<uint32_t>& indices);

    // The leaves in the form the GPU reads them, for a submesh inside the given sphere.
    std::vector<LeafVertex> PackLeaves(std::span<const Leaf> leaves, const glm::vec4& boundingSphere);

    // How the vertices move in the wind, in the form the GPU reads it, see WindVertex.
    std::vector<WindVertex> PackWind(std::span<const Vertex> vertices);

    // The vertices of a submesh in the form the GPU stores them, see PackedVertex.
    std::vector<PackedVertex> PackVertices(std::span<const Vertex> vertices);

    // A sphere around all the vertices: its centre in xyz, its radius in w. Culling tests against it.
    glm::vec4 ComputeBoundingSphere(std::span<const PackedVertex> vertices);
}
