// Rays and capsules against triangles, quickly: a tree of boxes over a set of
// triangles, the nearest triangle a ray meets, and whether a capsule touches
// any (the engine's overlap query, dao/core/Collision.h; DAOLib #233), and where
// a capsule moved along a line first touches one (its sweep; DAOLib #238). What bakes a level's light probes
// from its geometry in a second or two (DAOLib #65): a room and the rooms
// seen from it are half a million triangles, and a ray tried against each
// took a second a probe.
//
// The tree is made once over triangles that then stay as they are: each
// node a box and either two children or a few triangles, half of its
// triangles to each child by their centres along the box's longer side. A triangle is met
// from either side. Nothing here allocates while a ray is cast.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace dao::core
{

using Point = std::array<float, 3>;

struct Triangle
{
    Point a{};
    Point b{};
    Point c{};
};

// A capsule: the points within `radius` of the segment from p0 to p1. A sphere is one whose ends are the same point.
struct Capsule
{
    Point p0{};
    Point p1{};
    float radius = 0;
};

// Returns whether a capsule touches a triangle: some point of the triangle is within its radius of its segment.
bool Overlaps(const Capsule &capsule, const Triangle &triangle);

// Returns whether two capsules share a point.
bool Overlaps(const Capsule &capsule, const Capsule &other);

// Returns whether a capsule touches a solid box centred on the origin along the axes.
// @param halfExtents the box's half sizes along x, y and z
//
// The box is solid: a capsule wholly inside it overlaps it. Move the capsule into the box's space first.
bool Overlaps(const Capsule &capsule, const Point &halfExtents);

// Returns whether a triangle shares a point with a solid box along the axes.
// @param centre the box's centre
// @param halfExtents its half sizes; a negative one makes an empty box, which meets nothing
bool Overlaps(const Triangle &triangle, const Point &centre, const Point &halfExtents);

// Where a capsule swept along a move first touches a shape (the engine's PhysicsScene::SweepCapsule, DAOLib #238).
struct SweepHit
{
    float t = 0;           // along the move: 0 at its start, 1 at its end
    Point point{};         // on the shape's surface at the touch, as PhysX's contact point is
    Point normal{0, 0, 1}; // unit, from the point toward the capsule's segment: out of the surface, toward the capsule
    bool startsInside = false; // the capsule already touched the shape at the start, so t is 0
};

// Returns where a capsule moved by `motion` first touches a triangle, from either side of it.
// @param motion how far the capsule goes, whole: t = 1 is its end
// @return nullopt if it never does
//
// A capsule that already touches the shape is reported at t = 0 with startsInside. What PhysX itself reports
// there is not read (dev/COLLISION.md, section 6). At zero distance the normal is against the motion, or (0, 0, 1)
// with none.
std::optional<SweepHit> Sweep(const Capsule &capsule, const Point &motion, const Triangle &triangle);

// Returns where a capsule moved by `motion` first touches another capsule (a sphere has its ends the same point).
// The hit's point is on the other capsule's surface.
std::optional<SweepHit> Sweep(const Capsule &capsule, const Point &motion, const Capsule &other);

// Returns where a capsule moved by `motion` first touches a solid box centred on the origin along the axes.
// @param halfExtents the box's half sizes along x, y and z
std::optional<SweepHit> Sweep(const Capsule &capsule, const Point &motion, const Point &halfExtents);

// Where a ray met a triangle.
struct RayHit
{
    std::uint32_t triangle = 0; // its index in what the tree was made over
    float distance = 0;         // along the ray, in lengths of its direction
    float u = 0;                // the weight of the triangle's b there
    float v = 0;                // and of its c; a's is 1 - u - v
};

class TriangleTree
{
  public:
    // Makes the tree over `triangles`, which are copied.
    explicit TriangleTree(std::span<const Triangle> triangles);

    // Returns the nearest triangle a ray meets.
    // @param direction of any length but none; the hit's distance is in its lengths
    // @param least how far along the ray a hit counts from, so a ray that
    // starts on a surface does not meet it
    // @param most how far along it a hit still counts
    // @return nullopt if it meets none
    std::optional<RayHit> Cast(const Point &origin, const Point &direction, float least = 1e-3F,
                               float most = std::numeric_limits<float>::infinity()) const;

    // Returns whether a capsule touches any of the triangles.
    bool Overlaps(const Capsule &capsule) const;

    // Returns the earliest touch of a capsule moved by `motion` with any of the triangles, nullopt if none.
    std::optional<SweepHit> Sweep(const Capsule &capsule, const Point &motion) const;

    std::size_t Size() const
    {
        return triangles_.size();
    }
    const Triangle &At(std::size_t index) const
    {
        return triangles_[index];
    }

  private:
    struct Node
    {
        Point low{};
        Point high{};
        std::uint32_t first = 0; // of its triangles in order_, or its left child
        std::uint32_t right = 0; // its right child
        std::uint32_t count = 0; // of its triangles; 0 for a node with children
    };

    std::uint32_t Build(std::uint32_t first, std::uint32_t count, std::vector<Point> &centres);

    std::vector<Triangle> triangles_;
    std::vector<std::uint32_t> order_;
    std::vector<Node> nodes_;
};

} // namespace dao::core
