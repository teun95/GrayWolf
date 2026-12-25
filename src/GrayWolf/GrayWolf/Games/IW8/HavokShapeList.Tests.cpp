#include "stdafx.h"

#include "Games/IW8/HavokShapeList.h"

#include <array>
#include <cmath>
#include <cstring>

namespace IW8Havok
{
namespace
{
    using Bytes = std::vector<uint8_t>;

    template <class T>
    void Put(Bytes& B, size_t At, const T& V)
    {
        if (B.size() < At + sizeof(T)) B.resize(At + sizeof(T));
        std::memcpy(&B[At], &V, sizeof(T));
    }

    void Append(Bytes& To, const Bytes& B) { To.insert(To.end(), B.begin(), B.end()); }

    // A tagfile section: big-endian size, tag, contents
    Bytes Section(const std::string& Tag, const Bytes& Contents)
    {
        const uint32_t Size = (uint32_t)Contents.size() + 8;
        Bytes Out = { (uint8_t)(Size >> 24), (uint8_t)(Size >> 16), (uint8_t)(Size >> 8), (uint8_t)Size };
        Out.insert(Out.end(), Tag.begin(), Tag.end());
        Append(Out, Contents);
        return Out;
    }

    // A tagfile that describes itself: types (a size, at most one member), items, their data
    class Writer
    {
    public:
        uint32_t Type(const std::string& Name, uint32_t Size, const std::string& Member = {}, uint32_t Offset = 0)
        {
            Count++;
            Text(TypeNames, Name);
            Number(Names, Count - 1);
            Number(Names, 0);   // no templates
            // its number, parent, flags (8 a size, 0x20 members), size and alignment
            for (const uint32_t V : { Count, 0u, Member.empty() ? 8u : 0x28u, Size, 1u }) Number(Bodies, V);
            if (!Member.empty())
            {
                Text(FieldNames, Member);
                for (const uint32_t V : { 1u, Fields++, 0u, Offset, 0u }) Number(Bodies, V);
            }
            return Count;
        }

        // an item's number
        uint64_t Item(uint32_t Type, uint32_t Records, const Bytes& Contents)
        {
            Data.resize((Data.size() + 15) / 16 * 16);
            Put(Items, Items.size(), std::array<uint32_t, 3>{ Type | 0x10000000, (uint32_t)Data.size(), Records });
            Append(Data, Contents);
            return Items.size() / 12 - 1;
        }

        Bytes File() const
        {
            Bytes Numbered;
            Number(Numbered, Count + 1);
            Append(Numbered, Names);
            Bytes Types = Section("TST1", TypeNames);
            Append(Types, Section("FST1", FieldNames));
            Append(Types, Section("TNA1", Numbered));
            Append(Types, Section("TBDY", Bodies));
            Bytes All = Section("SDKV", { '2', '0', '1', '8', '0', '2', '0', '0' });
            Append(All, Section("DATA", Data));
            Append(All, Section("TYPE", Types));
            Append(All, Section("INDX", Section("ITEM", Items)));
            return Section("TAG0", All);
        }

    private:
        static void Text(Bytes& B, const std::string& S)
        {
            B.insert(B.end(), S.begin(), S.end());
            B.push_back(0);
        }
        // TNA1 / TBDY's packed integers, up to 14 bits
        static void Number(Bytes& B, uint32_t V)
        {
            if (V >= 0x80) B.push_back((uint8_t)(0x80 | V >> 8));
            B.push_back((uint8_t)V);
        }

        Bytes TypeNames, FieldNames, Names, Bodies, Data, Items = Bytes(12);   // (item 0: none)
        uint32_t Count = 0, Fields = 0;
    };

    using Vec4 = std::array<float, 4>;

    // Two shapes: a mesh (a quad, a triangle, an empty primitive, three external shapes: a turned and
    // scaled box, a flat plate, a capsule without a radius) and a box
    Bytes ShapeList()
    {
        Writer W;
        const uint32_t Pointer = W.Type("T*", 8), Char = W.Type("char", 1), Vector = W.Type("hkVector4f", 16);
        const uint32_t List = W.Type("HavokPhysicsShapeList", 0x78, "shapeTagData", 0x68);
        const uint32_t Tag = W.Type("HavokPhysicsShapeList::ShapeTagData", 8, "collisionFilterInfo", 0);
        const uint32_t Mesh = W.Type("hknpCompressedMeshShape", 0x80), MeshData = W.Type("hknpCompressedMeshShapeData", 0xc0);
        const uint32_t MeshSection = W.Type("section", 0x60), Two = W.Type("two", 2), Four = W.Type("four", 4), Eight = W.Type("eight", 8);
        const uint32_t External = W.Type("external", 0x70);
        const uint32_t Box = W.Type("hknpBoxShape", 0x48), Polytope = W.Type("hknpConvexPolytopeShape", 0x48), Capsule = W.Type("hknpCapsuleShape", 0x40);

        const auto Convex = [&](uint32_t Type, const std::vector<Vec4>& Vertices, const std::vector<Vec4>& Planes) {
            const auto Vectors = [&](const std::vector<Vec4>& All) {
                Bytes B;
                for (const Vec4& V : All) Put(B, B.size(), V);
                return (uint16_t)W.Item(Vector, (uint32_t)All.size(), B);
            };
            Bytes B(0x48);
            Put(B, 0x3a, Vectors(Vertices));
            if (!Planes.empty()) Put(B, 0x40, Vectors(Planes));
            return W.Item(Type, 1, B);
        };
        std::vector<Vec4> Corners;
        for (const float X : { -1.0f, 1.0f })
            for (const float Y : { -1.0f, 1.0f })
                for (const float Z : { -1.0f, 1.0f }) Corners.push_back({ X, Y, Z, 0 });
        const uint64_t Cube = Convex(Box, Corners, { { 1, 0, 0, -1 }, { -1, 0, 0, -1 }, { 0, 1, 0, -1 }, { 0, -1, 0, -1 }, { 0, 0, 1, -1 }, { 0, 0, -1, -1 } });
        // (its vertices not in order around it, its down plane first)
        const uint64_t Plate = Convex(Polytope, { { -1, -1, 0, 0 }, { 1, 1, 0, 0 }, { 1, -1, 0, 0 }, { -1, 1, 0, 0 } },
                                      { { 0, 0, -1, 0 }, { 0, 0, 1, 0 }, { 0, 0, -1, 0 }, { 0, 0, -1, 0 } });
        const uint64_t Line = Convex(Capsule, { { 0, 0, 0, 0 }, { 0, 0, 1, 0 } }, {});

        Bytes Placed(3 * 0x70);
        const auto Place = [&](size_t K, const std::array<Vec4, 5>& X, uint64_t Shape, uint16_t ShapeTag) {
            Put(Placed, K * 0x70, X);
            Put(Placed, K * 0x70 + 0x50, Shape);
            Put(Placed, K * 0x70 + 0x58, ShapeTag);
        };
        // a quarter turn around z after twice the length along x
        Place(0, { { { 0, 1, 0, 0 }, { -1, 0, 0, 0 }, { 0, 0, 1, 0 }, { 10, 0, 0, 0 }, { 2, 1, 1, 0 } } }, Cube, 1);
        const std::array<Vec4, 5> Raised = { { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 5, 0 }, { 1, 1, 1, 0 } } };
        Place(1, Raised, Plate, 0);
        Place(2, Raised, Line, 0);

        // five packed vertices (11, 11 and 10 bits; one unit a step), one shared (the domain's far corner)
        Bytes Packed, Shared, Numbers, Prims, Runs, Sec(0x60), Whole(0xc0), Shape(0x80);
        for (const auto& V : { std::array<uint32_t, 3>{ 0, 0, 0 }, { 2, 0, 0 }, { 2, 2, 0 }, { 0, 2, 0 }, { 0, 0, 3 } })
            Put(Packed, Packed.size(), V[0] | V[1] << 11 | V[2] << 22);
        Put(Shared, 0, ~uint64_t(0));
        // the shared vertex's number, then after each external primitive's vertex and one more its shape's (low, high)
        for (const uint16_t N : { 0, 0, 0, 0, 1, 0, 2, 0 }) Put(Numbers, Numbers.size(), N);
        for (const auto& P : { std::array<uint8_t, 4>{ 0, 1, 2, 3 }, { 0, 4, 5, 5 }, { 0xad, 0xde, 0xad, 0xde }, { 5, 5, 4, 5 }, { 7, 7, 4, 7 }, { 9, 9, 4, 9 } })
            Put(Prims, Prims.size(), P);
        for (const auto& R : { std::array<uint8_t, 4>{ 1, 0, 0, 1 }, { 0, 0, 1, 5 } }) Put(Runs, Runs.size(), R);
        Put(Sec, 0x30, std::array<float, 6>{ 0, 0, 0, 1, 1, 1 });
        Put(Sec, 0x58, std::array<uint8_t, 4>{ 5, 6, 2, 0 });
        Put(Whole, 0x40, Vec4{ 4, 4, 4, 0 });
        Put(Whole, 0x60, W.Item(MeshSection, 1, Sec));
        Put(Whole, 0x70, W.Item(Four, 6, Prims));
        Put(Whole, 0x80, W.Item(Two, 8, Numbers));
        Put(Whole, 0x90, W.Item(Four, 5, Packed));
        Put(Whole, 0xa0, W.Item(Eight, 1, Shared));
        Put(Whole, 0xb0, W.Item(Four, 2, Runs));
        Put(Shape, 0x48, W.Item(MeshData, 1, Whole));
        Put(Shape, 0x70, W.Item(External, 3, Placed));

        const std::string Name = "test.map:entity 1";
        Bytes Shapes, Names(16), Tags, Root(0x78);
        Put(Shapes, 0, W.Item(Mesh, 1, Shape));
        Put(Shapes, 8, Cube);
        Put(Names, 8, W.Item(Char, (uint32_t)Name.size(), Bytes(Name.begin(), Name.end())));
        Put(Tags, 0, std::array<uint32_t, 4>{ 0x1, 0, 0x10000, 0 });
        Put(Root, 0, W.Item(Pointer, 2, Shapes));
        Put(Root, 0x20, W.Item(Pointer, 2, Names));
        Put(Root, 0x68, W.Item(Tag, 2, Tags));
        W.Item(List, 1, Root);
        return W.File();
    }

    bool Near(double A, double B) { return std::abs(A - B) < 0.01; }

    // whether a brush is the box between Min and Max
    bool IsBox(const Maps::Brush& B, const std::array<double, 3>& Min, const std::array<double, 3>& Max)
    {
        int Found = 0;
        for (const Maps::BrushSide& S : B.Sides)
            for (int A = 0; A < 3; A++)
                Found += (Near(S.Normal[A], 1) && Near(S.Dist, Max[A])) || (Near(S.Normal[A], -1) && Near(S.Dist, -Min[A]));
        return B.Sides.size() == 6 && Found == 6;
    }

    // a mesh's vertices, triangle by triangle
    std::vector<std::array<float, 3>> Corners(const Shape& S)
    {
        std::vector<std::array<float, 3>> Out;
        for (const uint32_t V : S.Triangles)
        {
            const size_t At = (size_t)V * 3;
            if (At + 2 >= S.Vertices.size()) return {};
            Out.push_back({ S.Vertices[At], S.Vertices[At + 1], S.Vertices[At + 2] });
        }
        return Out;
    }
}

std::string SelfTest()
{
    std::string Failures;
    const auto Check = [&](bool Ok, const char* What) {
        if (!Ok) Failures += std::string("IW8Havok ") + What + "\n";
    };
    const Bytes File = ShapeList();
    std::vector<Shape> Shapes;
    std::vector<uint32_t> Contents;
    std::map<std::string, size_t> Counters;
    const bool Read = ReadShapeList(File.data(), File.size(), Shapes, Contents, Counters);
    Check(Read && Shapes.size() == 2 && Contents == std::vector<uint32_t>{ 0x1, 0x10000 }, "shape list");
    if (!Failures.empty()) return Failures;
    Check(Counters == std::map<std::string, size_t>{ { "havok_capsules_empty", 1 } }, "counters");
    Check(Shapes[0].Name.empty() && Shapes[1].Name == "test.map:entity 1", "names");

    const Shape& M = Shapes[0];
    const auto P = Corners(M);
    Check(M.TriangleContents == std::vector<uint32_t>{ 0x10000, 0x10000, 0x1, 0x1, 0x1 } && P.size() == 15, "triangles' contents");
    if (P.size() == 15)
    {
        using V = std::array<float, 3>;
        Check(P[0] == V{ 0, 0, 0 } && P[1] == V{ 64, 0, 0 } && P[2] == V{ 64, 64, 0 } && P[3] == P[0] && P[4] == P[2] && P[5] == V{ 0, 64, 0 }, "quad");
        Check(P[6] == V{ 0, 0, 0 } && P[7] == V{ 0, 0, 96 } && P[8] == V{ 128, 128, 128 }, "packed and shared vertices");
        // the plate: 64 units square, 160 up, both triangles facing up
        double Area = 0;
        bool Flat = true;
        for (size_t K = 9; K < 15; K += 3)
        {
            const double Twice = ((double)P[K + 1][0] - P[K][0]) * ((double)P[K + 2][1] - P[K][1]) - ((double)P[K + 1][1] - P[K][1]) * ((double)P[K + 2][0] - P[K][0]);
            Flat = Flat && Twice > 0;
            Area += Twice / 2;
            for (size_t J = K; J < K + 3; J++) Flat = Flat && Near(P[J][2], 160);
        }
        Check(Flat && Near(Area, 64 * 64), "flat convex piece");
    }
    Check(M.Brushes.size() == 1 && M.Brushes[0].Contents == 0x10000 && IsBox(M.Brushes[0], { 288, -64, -32 }, { 352, 64, 32 }), "placed box");
    Check(Shapes[1].Triangles.empty() && Shapes[1].Brushes.size() == 1 && IsBox(Shapes[1].Brushes[0], { -32, -32, -32 }, { 32, 32, 32 }), "box");

    // a tile is such a mesh, its tags another file's
    Shape Tile;
    Check(ReadTile(File.data(), File.size(), { 0x10, 0x20 }, Tile, Counters) && Tile.Vertices == M.Vertices && Tile.Triangles == M.Triangles &&
              Tile.TriangleContents == std::vector<uint32_t>{ 0x20, 0x20, 0x10, 0x10, 0x10 },
          "tile");
    Check(!ReadShapeList(File.data(), File.size() / 2, Shapes, Contents, Counters), "cut short");
    return Failures;
}
}
