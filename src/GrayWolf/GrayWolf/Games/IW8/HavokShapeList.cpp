#include "stdafx.h"

#include "Games/IW8/HavokShapeList.h"

#include "Games/Common/HavokTagfile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

namespace IW8Havok
{
namespace
{
    constexpr float Scale = 32.0f;   // game units per Havok unit

    // An external shape's transform: rotation columns, translation, scale (in Havok's units)
    struct Transform
    {
        float Col[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
        float T[3] = { 0, 0, 0 }, S[3] = { 1, 1, 1 };
        std::array<double, 3> Point(const std::array<float, 3>& P) const
        {
            std::array<double, 3> Out;
            for (int K = 0; K < 3; K++) Out[K] = (double)Col[0][K] * P[0] * S[0] + (double)Col[1][K] * P[1] * S[1] + (double)Col[2][K] * P[2] * S[2] + T[K];
            return Out;
        }
        // a plane's normal goes by the inverse scale
        std::array<double, 3> Normal(const std::array<float, 3>& N) const
        {
            std::array<double, 3> Out;
            for (int K = 0; K < 3; K++) Out[K] = (double)Col[0][K] * N[0] / S[0] + (double)Col[1][K] * N[1] / S[1] + (double)Col[2][K] * N[2] / S[2];
            return Out;
        }
    };

    class Reader
    {
    public:
        Reader(const Havok::Tagfile& F, std::map<std::string, size_t>& Counters) : F(F), Counters(Counters) {}

        std::vector<uint32_t> Contents;   // per shape tag

        // the shape the pointer at Field names; one of a mesh's external shapes (External) is convex
        void Read(size_t Field, uint16_t Tag, const Transform& X, bool External, Shape& Out)
        {
            const uint64_t Item = F.Read<uint64_t>(Field);
            if (Item == 0 || Item >= F.Items.size() || F.Items[(size_t)Item].Type >= F.Types.size())
            {
                Counters["havok_shapes_unread"]++;
                return;
            }
            const std::string& Class = F.Types[F.Items[(size_t)Item].Type].Name;
            const size_t At = F.Items[(size_t)Item].Offset;
            if (Class == "hknpCompressedMeshShape" && !External)
                Mesh(At, Out);
            else if (Class == "hknpConvexPolytopeShape" || Class == "hknpBoxShape")
                Convex(At, Tag, X, Out);
            else if (Class == "hknpCapsuleShape" && F.Read<float>(At + 0x20) == 0.0f)
                Counters["havok_capsules_empty"]++;   // no radius: a line, no volume (tunnels has one)
            else
                Counters["havok_shapes_unknown"]++;
        }

        // hknpCompressedMeshShape: its data at 0x48, its external shapes at 0x70 (0x70 each:
        // rotation columns 0, 0x10, 0x20, translation 0x30, scale 0x40, the shape 0x50, its tag u16
        // 0x58). The data (hknpCompressedMeshShapeData): the tree's domain 0x30 and 0x40, then
        // sections, primitives, shared vertex numbers, packed vertices, shared vertices, data runs
        void Mesh(size_t At, Shape& Out)
        {
            const Havok::Run Data = F.Target(At + 0x48);
            const Havok::Run Sections = Records(Data.Offset + 0x60, 0x60), Prims = Records(Data.Offset + 0x70, 4);
            const Havok::Run Numbers = Records(Data.Offset + 0x80, 2), Packed = Records(Data.Offset + 0x90, 4);
            const Havok::Run Shared = Records(Data.Offset + 0xa0, 8), Runs = Records(Data.Offset + 0xb0, 4);
            const Havok::Run External = Records(At + 0x70, 0x70);
            if (Data.Count == 0 || Sections.Count == 0 || Prims.Count == 0)
            {
                Counters["havok_meshes_unread"]++;
                return;
            }
            const auto Min = F.Read<std::array<float, 3>>(Data.Offset + 0x30), Max = F.Read<std::array<float, 3>>(Data.Offset + 0x40);
            std::unordered_map<int64_t, uint32_t> Index;   // shared vertex (packed: ~its number) -> Out's
            for (uint32_t S = 0; S < Sections.Count; S++)
            {
                const size_t Sec = Sections.At(S);
                const auto Codec = F.Read<std::array<float, 6>>(Sec + 0x30);   // packed vertices: offset, scale
                // the first packed vertex, shared number, primitive and data run
                const auto First = F.Read<std::array<uint32_t, 4>>(Sec + 0x48);
                const uint32_t PackedHere = F.Read<uint8_t>(Sec + 0x58), PrimsHere = F.Read<uint8_t>(Sec + 0x59), RunsHere = F.Read<uint8_t>(Sec + 0x5a);
                const int64_t Page = (int64_t)F.Read<uint8_t>(Sec + 0x5b) << 16;   // the shared numbers' high bits
                // a data run: {u16 tag, u8 first primitive, u8 count}
                std::array<uint16_t, 256> Tags;
                Tags.fill(0xffff);
                for (uint32_t R = 0; R < RunsHere && (uint64_t)First[3] + R < Runs.Count; R++)
                {
                    const size_t Run = Runs.At(First[3] + R);
                    const uint32_t From = F.Read<uint8_t>(Run + 2), Count = F.Read<uint8_t>(Run + 3);
                    for (uint32_t K = From; K < From + Count && K < 256; K++) Tags[K] = F.Read<uint16_t>(Run);
                }
                // the J-th of the section's shared numbers, -1 when outside
                const auto Number = [&](uint32_t J) -> int64_t {
                    if ((uint64_t)First[1] + J >= Numbers.Count) return -1;
                    return F.Read<uint16_t>(Numbers.At(First[1] + J));
                };
                // a primitive's vertex -> Out's, or -1: packed 11, 11 and 10 bits in the codec, shared
                // 21, 21 and 22 across the domain
                const auto Vertex = [&](uint32_t I) -> int64_t {
                    int64_t Key;
                    float V[3];
                    if (I < PackedHere)
                    {
                        const uint64_t N = (uint64_t)First[0] + I;
                        if (N >= Packed.Count) return -1;
                        Key = ~(int64_t)N;
                        const uint32_t Q = F.Read<uint32_t>(Packed.At((uint32_t)N));
                        V[0] = Codec[0] + (float)(Q & 0x7FF) * Codec[3];
                        V[1] = Codec[1] + (float)((Q >> 11) & 0x7FF) * Codec[4];
                        V[2] = Codec[2] + (float)(Q >> 22) * Codec[5];
                    }
                    else
                    {
                        const int64_t N = Number(I - PackedHere);
                        if (N < 0 || (Page | N) >= (int64_t)Shared.Count) return -1;
                        Key = Page | N;
                        const uint64_t Q = F.Read<uint64_t>(Shared.At((uint32_t)Key));
                        const uint32_t Bits[3] = { (uint32_t)(Q & 0x1FFFFF), (uint32_t)((Q >> 21) & 0x1FFFFF), (uint32_t)(Q >> 42) };
                        for (int A = 0; A < 3; A++) V[A] = Min[A] + (float)Bits[A] * ((Max[A] - Min[A]) / (float)((1u << (A < 2 ? 21 : 22)) - 1));
                    }
                    const auto [It, New] = Index.try_emplace(Key, (uint32_t)(Out.Vertices.size() / 3));
                    if (New)
                        for (const float C : V) Out.Vertices.push_back(C * Scale);
                    return It->second;
                };
                for (uint32_t K = 0; K < PrimsHere && (uint64_t)First[2] + K < Prims.Count; K++)
                {
                    const auto P = F.Read<std::array<uint8_t, 4>>(Prims.At(First[2] + K));
                    if (P[0] == P[2] && P[1] == P[3] && P[0] != P[1]) continue;   // 0xdeaddead: none
                    if (P[0] == P[1] && P[0] == P[3])
                    {
                        // not of vertices: its kind third (4: an external shape, its number the third
                        // and fourth of the shared numbers from a on)
                        const int64_t Low = P[0] >= PackedHere ? Number(P[0] - PackedHere + 2) : -1;
                        const int64_t High = P[0] >= PackedHere ? Number(P[0] - PackedHere + 3) : -1;
                        const int64_t N = Low < 0 || High < 0 ? -1 : Low | High << 16;
                        if (P[2] != 4 || N < 0 || N >= (int64_t)External.Count)
                        {
                            Counters["havok_primitives_unknown"]++;
                            continue;
                        }
                        const size_t E = External.At((uint32_t)N);
                        Transform X;
                        for (int C = 0; C < 3; C++)
                            for (int J = 0; J < 3; J++) X.Col[C][J] = F.Read<float>(E + C * 0x10 + J * 4);
                        for (int J = 0; J < 3; J++) X.T[J] = F.Read<float>(E + 0x30 + J * 4), X.S[J] = F.Read<float>(E + 0x40 + J * 4);
                        Read(E + 0x50, F.Read<uint16_t>(E + 0x58), X, true, Out);
                        continue;
                    }
                    // a triangle (a, b, c, c) or a quad (a, b, c and a, c, d)
                    const int64_t Ia = Vertex(P[0]), Ib = Vertex(P[1]), Ic = Vertex(P[2]), Id = Vertex(P[3]);
                    if (Ia < 0 || Ib < 0 || Ic < 0 || Id < 0)
                    {
                        Counters["havok_triangles_unread"]++;
                        continue;
                    }
                    const uint32_t Flags = ContentsOf(Tags[K]);
                    Out.Triangles.insert(Out.Triangles.end(), { (uint32_t)Ia, (uint32_t)Ib, (uint32_t)Ic });
                    Out.TriangleContents.push_back(Flags);
                    if (P[2] == P[3]) continue;
                    Out.Triangles.insert(Out.Triangles.end(), { (uint32_t)Ia, (uint32_t)Ic, (uint32_t)Id });
                    Out.TriangleContents.push_back(Flags);
                }
            }
        }

    private:
        const Havok::Tagfile& F;
        std::map<std::string, size_t>& Counters;

        uint32_t ContentsOf(uint32_t Tag) const { return Tag < Contents.size() ? Contents[Tag] : 0; }

        // an array of records of Stride bytes: Count 0 when they do not fit
        Havok::Run Records(size_t At, uint32_t Stride) const
        {
            Havok::Run R = F.Target(At);
            if (R.Stride != Stride) return {};
            return R;
        }

        // hknpConvexShape: the item numbers (u16) of its vertices at 0x3a and planes at 0x40, vec4
        // each (a plane: normal, d; n . p + d <= 0 inside)
        Havok::Run Vectors(size_t At) const
        {
            Havok::Run R;
            const uint16_t Item = F.Read<uint16_t>(At);
            if (Item == 0 || Item >= F.Items.size()) return R;
            const Havok::Item& I = F.Items[Item];
            if (I.Offset > F.DataSize || (uint64_t)I.Count * 16 > F.DataSize - I.Offset) return R;
            R.Offset = I.Offset, R.Count = I.Count, R.Stride = 16;
            return R;
        }

        void Convex(size_t Shape_, uint16_t Tag, const Transform& X, Shape& Out)
        {
            const Havok::Run Vertices = Vectors(Shape_ + 0x3a), Planes = Vectors(Shape_ + 0x40);
            std::vector<std::array<double, 3>> Points;
            for (uint32_t K = 0; K < Vertices.Count; K++)
            {
                const auto V = F.Read<std::array<float, 3>>(Vertices.At(K));
                Points.push_back(X.Point(V));
            }
            Maps::Brush B;
            B.Contents = ContentsOf(Tag);
            for (uint32_t K = 0; K < Planes.Count && !Points.empty(); K++)
            {
                const auto P = F.Read<std::array<float, 3>>(Planes.At(K));
                std::array<double, 3> N = X.Normal(P);
                const double Length = std::sqrt(N[0] * N[0] + N[1] * N[1] + N[2] * N[2]);
                if (!(Length > 1e-6)) continue;
                // through the farthest vertex
                double Far = -1e300;
                for (double& C : N) C /= Length;
                for (const auto& Q : Points) Far = (std::max)(Far, N[0] * Q[0] + N[1] * Q[1] + N[2] * Q[2]);
                Maps::BrushSide S;
                for (int A = 0; A < 3; A++) S.Normal[A] = (float)N[A];
                S.Dist = (float)(Far * Scale);
                const bool Same = std::any_of(B.Sides.begin(), B.Sides.end(), [&](const Maps::BrushSide& O) {
                    return O.Normal[0] == S.Normal[0] && O.Normal[1] == S.Normal[1] && O.Normal[2] == S.Normal[2];
                });
                if (!Same) B.Sides.push_back(S);
            }
            if (B.Sides.size() < 4)
            {
                if (!Plate(Points, B, Out)) Counters["havok_convex_unread"]++;
                return;
            }
            Out.Brushes.push_back(std::move(B));
        }

        // A flat piece (embassy's: four vertices, two opposite planes) encloses nothing as a
        // brush: its outline as triangles, facing the way its most upward plane does
        bool Plate(std::vector<std::array<double, 3>> Points, const Maps::Brush& B, Shape& Out)
        {
            if (Points.size() < 3 || B.Sides.empty()) return false;
            const auto Up = std::max_element(B.Sides.begin(), B.Sides.end(), [](const Maps::BrushSide& L, const Maps::BrushSide& R) { return L.Normal[2] < R.Normal[2]; });
            const std::array<double, 3> N = { Up->Normal[0], Up->Normal[1], Up->Normal[2] };
            const auto Cross = [](const std::array<double, 3>& L, const std::array<double, 3>& R) {
                return std::array<double, 3>{ L[1] * R[2] - L[2] * R[1], L[2] * R[0] - L[0] * R[2], L[0] * R[1] - L[1] * R[0] };
            };
            const auto Dot = [](const std::array<double, 3>& L, const std::array<double, 3>& R) { return L[0] * R[0] + L[1] * R[1] + L[2] * R[2]; };
            const auto From = [](const std::array<double, 3>& L, const std::array<double, 3>& R) { return std::array<double, 3>{ L[0] - R[0], L[1] - R[1], L[2] - R[2] }; };
            // the corners in order around the normal
            std::array<double, 3> Centre = { 0, 0, 0 };
            for (const auto& P : Points)
                for (int A = 0; A < 3; A++) Centre[A] += P[A] / (double)Points.size();
            const std::array<double, 3> U = From(Points[0], Centre), V = Cross(N, U);
            const auto Angle = [&](const std::array<double, 3>& P) { return std::atan2(Dot(From(P, Centre), V), Dot(From(P, Centre), U)); };
            std::sort(Points.begin(), Points.end(), [&](const auto& L, const auto& R) { return Angle(L) < Angle(R); });
            double Area = 0;
            for (size_t K = 2; K < Points.size(); K++) Area += Dot(Cross(From(Points[K - 1], Points[0]), From(Points[K], Points[0])), N);
            if (!(Area > 1e-6)) return false;
            const uint32_t First = (uint32_t)(Out.Vertices.size() / 3);
            for (const auto& P : Points)
                for (const double C : P) Out.Vertices.push_back((float)(C * Scale));
            for (uint32_t K = 2; K < Points.size(); K++)
            {
                Out.Triangles.insert(Out.Triangles.end(), { First, First + K - 1, First + K });
                Out.TriangleContents.push_back(B.Contents);
            }
            return true;
        }
    };
}

bool ReadShapeList(const uint8_t* Data, size_t Size, std::vector<Shape>& Out, std::vector<uint32_t>& Contents,
                   std::map<std::string, size_t>& Counters)
{
    // HavokPhysicsShapeList: shapes 0 (pointers), names 0x20 (strings), the shape tags' 0x68
    Havok::Tagfile F;
    Reader R(F, Counters);
    const int64_t List = F.Open(Data, Size) ? F.ObjectOf("HavokPhysicsShapeList") : -1;
    if (List < 0 || !Havok::ShapeTagContents(F, R.Contents))
    {
        Counters["havok_shape_lists_unread"]++;
        return false;
    }
    const uint32_t Type = F.TypeNamed("HavokPhysicsShapeList");
    const Havok::Run Shapes = F.Target((size_t)List), Names = F.Target((size_t)List + 0x20);
    if (F.Types[Type].Size == 0 || (Shapes.Count != 0 && Shapes.Stride != 8))
    {
        Counters["havok_shape_lists_unread"]++;
        return false;
    }
    Out.assign(Shapes.Count, {});
    for (uint32_t K = 0; K < Shapes.Count; K++)
    {
        if (K < Names.Count && Names.Stride == 8) Out[K].Name = F.Text((uint32_t)F.Read<uint64_t>(Names.At(K)));
        R.Read(Shapes.At(K), 0xffff, {}, false, Out[K]);
    }
    Contents = std::move(R.Contents);
    return true;
}

bool ReadTile(const uint8_t* Data, size_t Size, const std::vector<uint32_t>& Contents, Shape& Out, std::map<std::string, size_t>& Counters)
{
    Havok::Tagfile F;
    Reader R(F, Counters);
    const int64_t Mesh = F.Open(Data, Size) ? F.ObjectOf("hknpCompressedMeshShape") : -1;
    if (Mesh < 0)
    {
        Counters["havok_tiles_unread"]++;
        return false;
    }
    R.Contents = Contents;
    R.Mesh((size_t)Mesh, Out);
    return true;
}
}
