#pragma once

// Modern Warfare (2019)'s collision: Havok 2018.2 (hknp) shapes in tagfiles that describe
// themselves (Games/Common/HavokTagfile.h). The clip map's holds the world's shape, map_ents' the
// brush models'; each is a HavokPhysicsShapeList: an array of shapes, their names
// ("<prefab>.map:entity N") and the shape tags' records (the content flags at 0). A shape is an
// hknpCompressedMeshShape: triangles and quads in sections, as Infinite Warfare's
// (Games/IW7/HavokShapes.h), and convex pieces kept whole beside them (its external shapes:
// hknpConvexPolytopeShape, hknpBoxShape; a flat one is written as triangles). Havok's unit is 32 of the game's. A streamed level (cp_landlord)
// keeps most of its world in collisiontile assets, each tagfile one such mesh, its tags the clip map's.

#include "MapScene.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace IW8Havok
{
    // One shape, in the game's units: its convex pieces as brushes (contents from their tag), its
    // triangles (three vertex numbers each, three floats per vertex) and each triangle's contents
    struct Shape
    {
        std::string Name;
        std::vector<Maps::Brush> Brushes;
        std::vector<float> Vertices;
        std::vector<uint32_t> Triangles;
        std::vector<uint32_t> TriangleContents;
    };

    // The shapes of the tagfile at Data (Size bytes), a HavokPhysicsShapeList; false when it is
    // none. Contents gets each shape tag's content flags. Counters says what could not be read (havok_*).
    bool ReadShapeList(const uint8_t* Data, size_t Size, std::vector<Shape>& Out, std::vector<uint32_t>& Contents,
                       std::map<std::string, size_t>& Counters);

    // The mesh of a collisiontile's tagfile, its tags' flags in Contents (the clip map's); false when it is none
    bool ReadTile(const uint8_t* Data, size_t Size, const std::vector<uint32_t>& Contents, Shape& Out, std::map<std::string, size_t>& Counters);

    // self-test: a shape list made here, read back; "" or the failures, a line each
    std::string SelfTest();
}
