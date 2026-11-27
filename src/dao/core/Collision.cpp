// dao/core/Collision.h: a level's static physics from its .opf, and a
// placeable model's shapes from its .phy. The engine's side of both is
// lib-agent-2's reading of 2026-10-18 in the GOG exe, dev/COLLISION.md; the
// files' side was read 2026-10-18 over every one the game takes:
//
//   All 132 .opf (packages/core/env/; 81 of the 213 levels, the add-ins'
//   among them, have none, only the .arl's binary copy): every one framed as
//   the header says, its counts of records its counts of actors and shapes,
//   every userProperties its actor's record and then one a shape. 65,896
//   actors, none with a body; 98,996 shapes: 62,784 boxes, 24,751 capsules,
//   9,176 triangle meshes, 2,285 spheres, nothing else. No shape is a
//   trigger, none has raycasting or scene queries off, every materialIndex is
//   0. Every actor record is (-1, 0, room, n); a shape record's third word is
//   often 0xBAADF00D, the debug heap's unwritten memory. lak302d's actor
//   records are the .arl's own (lib-agent-2).
//   All 17,763 .phy: 30,875 shapes, MMHShapeType 1 with sphs (214), 2 with
//   boxs (3,619), 3 with caps (20,037), 5 with mshs (7,005); each cobj's
//   parent a "node" (24,202 shapes) or a "mshh" (6,673), its type 1 or 2 and
//   its MMHCollisionGroup 0. The masks built from them: 0x81000002 (19,228),
//   0x82002020, 0x81002020, 0x80010000, 0x81000004 (656), and twelve rarer.
//
// The .opf's poses were checked against a room's model: lak302d's Actor_1,
// tvi_smdrfrme_0.GOB at (0, -72, 2.5), is room 1101's model at its place,
// turned by (0, 0, -0.7071, 0.7071), which is the matrix whose rows are the
// pose's first three numbers and the next three. So the numbers are rows.
#include "dao/core/Collision.h"

#include "dao/core/Bytes.h"
#include "dao/core/XmlTags.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <string_view>
#include <system_error>
#include <utility>

namespace dao::core::collision
{

namespace
{

// The fields' labels (dev/gff4_fields.csv).
constexpr std::uint32_t kMmhName = 6000;
constexpr std::uint32_t kObjType = 6057; // MMHNodeCollisionObjType
constexpr std::uint32_t kShapeType = 6058;
constexpr std::uint32_t kShapeRotation = 6060;
constexpr std::uint32_t kShapePosition = 6061;
constexpr std::uint32_t kMaskAll = 6063;
constexpr std::uint32_t kMaskItems = 6065;
constexpr std::uint32_t kMaskCreatures = 6066;
constexpr std::uint32_t kMaskPlaceables = 6067;
constexpr std::uint32_t kMaskTriggers = 6068;
constexpr std::uint32_t kMaskStaticGeometry = 6069;
constexpr std::uint32_t kMaskNonwalkable = 6070;
constexpr std::uint32_t kBoxDim = 6071;
constexpr std::uint32_t kRadius = 6072;
constexpr std::uint32_t kHeight = 6073;
constexpr std::uint32_t kShapeVolume = 6240;
constexpr std::uint32_t kShapeName = 6241;
constexpr std::uint32_t kAllowEmitterSpawn = 6244;
constexpr std::uint32_t kFadeable = 6252;
constexpr std::uint32_t kMaskWater = 6277;
constexpr std::uint32_t kMaskTerrainWall = 6295;
constexpr std::uint32_t kMaskWalkable = 6305;
constexpr std::uint32_t kTypeStruct = 6998;   // MMHShapeTypeStruct
constexpr std::uint32_t kCookedStream = 6077; // MMHShapeCookedDataStream, in a mesh shape's mshs
constexpr std::uint32_t kChildren = 6999;

constexpr std::size_t kActorRecordSize = 16;
constexpr std::size_t kShapeRecordSize = 12;

// --- the .opf's XML

std::string_view Trimmed(std::string_view text)
{
    while (!text.empty() && xml::Space(text.front()))
    {
        text.remove_prefix(1);
    }
    while (!text.empty() && xml::Space(text.back()))
    {
        text.remove_suffix(1);
    }
    return text;
}

// Calls take(word) with each of text's words between spaces.
template <class Take> void ForEachWord(std::string_view text, Take &&take)
{
    std::size_t at = 0;
    while (at < text.size())
    {
        while (at < text.size() && xml::Space(text[at]))
        {
            ++at;
        }
        std::size_t end = at;
        while (end < text.size() && !xml::Space(text[end]))
        {
            ++end;
        }
        if (end > at)
        {
            take(text.substr(at, end - at));
        }
        at = end;
    }
}

template <class T> std::optional<T> NumberOf(std::string_view word)
{
    T value{};
    const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), value);
    if (error != std::errc{} || end != word.data() + word.size())
    {
        return std::nullopt;
    }
    return value;
}

template <class T> std::vector<T> NumbersOf(std::string_view text)
{
    std::vector<T> out;
    ForEachWord(text, [&out](std::string_view word) {
        if (const std::optional<T> value = NumberOf<T>(word))
        {
            out.push_back(*value);
        }
    });
    return out;
}

template <class T> T AttributeNumber(std::string_view tag, std::string_view name, T otherwise)
{
    const std::optional<std::string> text = xml::Attribute(tag, name);
    return text ? NumberOf<T>(*text).value_or(otherwise) : otherwise;
}

// An actor's userProperties, "a,b,c": its record's index, then each of its shapes'.
std::vector<std::int32_t> RecordIndices(std::string text)
{
    std::ranges::replace(text, ',', ' ');
    return NumbersOf<std::int32_t>(text);
}

// A pose's twelve numbers: the turn's rows, then the translation. Fewer leave it as it was.
void ReadPose(std::string_view text, Pose &pose)
{
    const std::vector<float> numbers = NumbersOf<float>(text);
    if (numbers.size() < 12)
    {
        return;
    }
    for (std::size_t i = 0; i < 9; ++i)
    {
        pose.rotation[i] = numbers[i];
    }
    pose.translation = {numbers[9], numbers[10], numbers[11]};
}

Kind KindOf(std::string_view element)
{
    if (element == "NxBoxShapeDesc")
    {
        return Kind::Box;
    }
    if (element == "NxCapsuleShapeDesc")
    {
        return Kind::Capsule;
    }
    if (element == "NxSphereShapeDesc")
    {
        return Kind::Sphere;
    }
    if (element == "NxTriangleMeshShapeDesc")
    {
        return Kind::Mesh;
    }
    if (element == "NxConvexShapeDesc")
    {
        return Kind::Convex;
    }
    return Kind::Unknown;
}

// A shape's element, NxBoxShapeDesc and kin, as against NxShapeDesc within it.
bool IsShapeElement(std::string_view element)
{
    return element != "NxShapeDesc" && element.starts_with("Nx") && element.ends_with("ShapeDesc");
}

// The stream's elements in turn, each with the element it is in: the actors, their shapes, the meshes.
class Reader
{
  public:
    Reader(std::string_view text, StaticPhysics &out) : text_(text), out_(out)
    {
    }

    void Run()
    {
        xml::ForEachTag(text_, [this](std::string_view tag) { Take(tag); });
    }

    // Each actor's userProperties: its record's index, then its shapes'.
    const std::vector<std::vector<std::int32_t>> &Records() const
    {
        return records_;
    }

  private:
    // The text after a tag up to the next one.
    std::string_view TextAfter(std::string_view tag) const
    {
        const std::size_t from = static_cast<std::size_t>(tag.data() - text_.data()) + tag.size() + 1;
        if (from >= text_.size())
        {
            return {};
        }
        const std::size_t to = text_.find('<', from);
        return Trimmed(text_.substr(from, to == std::string_view::npos ? std::string_view::npos : to - from));
    }

    std::string_view Parent() const
    {
        return open_.empty() ? std::string_view{} : open_.back();
    }

    void Take(std::string_view tag)
    {
        if (tag.starts_with('/'))
        {
            if (!open_.empty())
            {
                if (open_.back() == "NxActorDesc")
                {
                    actor_ = nullptr;
                }
                else if (IsShapeElement(open_.back()))
                {
                    shape_ = nullptr;
                }
                open_.pop_back();
            }
            return;
        }
        const std::string_view element = xml::ElementOf(tag);
        Open(element, tag);
        if (!tag.ends_with('/'))
        {
            open_.push_back(element);
        }
    }

    void Open(std::string_view element, std::string_view tag)
    {
        const std::string_view parent = Parent();
        if (element == "NxTriangleMeshDesc")
        {
            std::string id = xml::Attribute(tag, "id").value_or("");
            meshIds_[id] = static_cast<std::int32_t>(out_.meshes.size());
            out_.meshes.emplace_back().id = std::move(id);
        }
        else if (parent == "NxSimpleTriangleMesh" && !out_.meshes.empty())
        {
            Mesh(element, tag);
        }
        else if (element == "NxActorDesc")
        {
            OpenActor(tag);
        }
        else if (actor_ != nullptr && parent == "NxActorDesc")
        {
            ActorChild(element, tag);
        }
        else if (shape_ != nullptr && parent == "NxShapeDesc")
        {
            ShapeChild(element, tag);
        }
        else if (shape_ != nullptr && element == "NxShapeDesc")
        {
            shape_->name = xml::Attribute(tag, "name").value_or("");
        }
    }

    void Mesh(std::string_view element, std::string_view tag)
    {
        TriangleMesh &mesh = out_.meshes.back();
        if (element == "points")
        {
            const std::vector<float> numbers = NumbersOf<float>(TextAfter(tag));
            for (std::size_t i = 0; i + 2 < numbers.size(); i += 3)
            {
                mesh.points.push_back({numbers[i], numbers[i + 1], numbers[i + 2]});
            }
        }
        else if (element == "triangles")
        {
            const std::vector<std::uint32_t> numbers = NumbersOf<std::uint32_t>(TextAfter(tag));
            for (std::size_t i = 0; i + 2 < numbers.size(); i += 3)
            {
                mesh.triangles.push_back({numbers[i], numbers[i + 1], numbers[i + 2]});
            }
        }
    }

    void OpenActor(std::string_view tag)
    {
        Actor &actor = out_.actors.emplace_back();
        actor.id = xml::Attribute(tag, "id").value_or("");
        actor.name = xml::Attribute(tag, "name").value_or("");
        actor.hasBody = xml::Attribute(tag, "hasBody").value_or("") == "true";
        records_.push_back(RecordIndices(xml::Attribute(tag, "userProperties").value_or("")));
        actor_ = &actor;
        shape_ = nullptr;
    }

    void ActorChild(std::string_view element, std::string_view tag)
    {
        if (element == "globalPose")
        {
            ReadPose(TextAfter(tag), actor_->globalPose);
        }
        else if (element == "group")
        {
            actor_->group = NumberOf<std::uint32_t>(TextAfter(tag)).value_or(0);
        }
        else if (IsShapeElement(element))
        {
            StaticShape &shape = actor_->shapes.emplace_back();
            shape.kind = KindOf(element);
            if (const std::optional<std::string> dimensions = xml::Attribute(tag, "dimensions"))
            {
                const std::vector<float> numbers = NumbersOf<float>(*dimensions);
                if (numbers.size() == 3)
                {
                    shape.dimensions = {numbers[0], numbers[1], numbers[2]};
                }
            }
            shape.radius = AttributeNumber<float>(tag, "radius", 0.0F);
            shape.height = AttributeNumber<float>(tag, "height", 0.0F);
            if (const std::optional<std::string> mesh = xml::Attribute(tag, "meshData"))
            {
                const auto found = meshIds_.find(*mesh);
                shape.mesh = found == meshIds_.end() ? -1 : found->second;
            }
            shape_ = &shape;
        }
    }

    void ShapeChild(std::string_view element, std::string_view tag)
    {
        if (element == "localPose")
        {
            ReadPose(TextAfter(tag), shape_->localPose);
        }
        else if (element == "group")
        {
            shape_->group = NumberOf<std::uint32_t>(TextAfter(tag)).value_or(0);
        }
        else if (element == "NxGroupsMask")
        {
            shape_->groupsMask = {
                AttributeNumber<std::uint32_t>(tag, "bits0", 0), AttributeNumber<std::uint32_t>(tag, "bits1", 0),
                AttributeNumber<std::uint32_t>(tag, "bits2", 0), AttributeNumber<std::uint32_t>(tag, "bits3", 0)};
        }
    }

    std::string_view text_;
    StaticPhysics &out_;
    std::vector<std::string_view> open_;
    std::map<std::string, std::int32_t, std::less<>> meshIds_;
    std::vector<std::vector<std::int32_t>> records_;
    // Pointers into out_'s vectors: a new actor drops both, a new shape the last shape's.
    Actor *actor_ = nullptr;
    StaticShape *shape_ = nullptr;
};

// Gives each actor and shape its record's index from its userProperties, and each actor its record's room, as
// NXU_notifyActor (0x0082A6F0) points their userData at the records.
void Link(StaticPhysics &physics, const std::vector<std::vector<std::int32_t>> &records)
{
    for (std::size_t a = 0; a < physics.actors.size() && a < records.size(); ++a)
    {
        Actor &actor = physics.actors[a];
        const std::vector<std::int32_t> &indices = records[a];
        if (indices.empty())
        {
            continue;
        }
        actor.record = indices[0];
        if (actor.record >= 0 && static_cast<std::size_t>(actor.record) < physics.actorRecords.size())
        {
            actor.room = physics.actorRecords[static_cast<std::size_t>(actor.record)].room;
        }
        for (std::size_t s = 0; s < actor.shapes.size() && s + 1 < indices.size(); ++s)
        {
            actor.shapes[s].record = indices[s + 1];
        }
    }
}

// --- the .arl's binary stream
//
// NXU's binary form (DAOLib #197), as the files hold it, read 2026-10-19 against the XML of all 132 levels that have
// both (dev/COLLISION.md). The stream is "NXUSTREAM", two zero bytes, the SDK's version and NXU's (u32 each), then
// blocks. A block is a 16-byte head, 0x00ABCDEF, its type, its length from the head's start to its end, and
// 0x01234567, then its own fields, then the blocks it holds. A string is a u32 length, and for a length over 0 that
// many characters and a NUL. The types are the NXU classes' numbers, which move with the SDK's version.

constexpr std::uint32_t kBlockMagic = 0x00ABCDEF;
constexpr std::uint32_t kBlockEnd = 0x01234567;
constexpr std::size_t kBlockHead = 16;
constexpr std::size_t kStreamHead = 19;
constexpr std::size_t kMaxDepth = 8;
constexpr std::uint32_t kMeshFlag16Bit = 2; // NX_MF_16_BIT_INDICES

// The block types of the classes this reads.
struct BlockTypes
{
    std::uint32_t sdk = 0;
    std::uint32_t shapeDesc = 0;
    std::uint32_t box = 0;
    std::uint32_t sphere = 0;
    std::uint32_t capsule = 0;
    std::uint32_t mesh = 0;
    std::uint32_t actor = 0;
    // The same in every version seen.
    std::uint32_t simpleMesh = 7;
    std::uint32_t meshDesc = 9;
    std::uint32_t groupsMask = 17;
};

// SDK 272 (0x110) is the 132 levels with an .opf; 281 (0x119) is 18 of the 26 core levels without one.
constexpr BlockTypes kTypes[] = {
    {.sdk = 272, .shapeDesc = 31, .box = 32, .sphere = 34, .capsule = 35, .mesh = 38, .actor = 41},
    {.sdk = 281, .shapeDesc = 32, .box = 33, .sphere = 35, .capsule = 36, .mesh = 39, .actor = 42},
};

struct Block
{
    std::uint32_t type = 0;
    std::size_t body = 0; // after the head
    std::size_t end = 0;
};

// Reads fields in turn, and fails once at the first that runs past its end.
class Cursor
{
  public:
    Cursor(std::span<const std::byte> bytes, std::size_t at, std::size_t end) : bytes_(bytes.first(end)), at_(at)
    {
    }

    template <class T> T Take()
    {
        const std::optional<T> value = ReadAt<T>(bytes_, at_);
        if (!value)
        {
            failed_ = true;
            return T{};
        }
        at_ += sizeof(T);
        return *value;
    }

    void Skip(std::size_t count)
    {
        if (count > bytes_.size() - std::min(at_, bytes_.size()))
        {
            failed_ = true;
            return;
        }
        at_ += count;
    }

    std::string String()
    {
        const auto length = Take<std::uint32_t>();
        if (failed_ || length == 0)
        {
            return {};
        }
        const std::size_t from = at_;
        Skip(std::size_t{length} + 1);
        return failed_ ? std::string{} : std::string(reinterpret_cast<const char *>(bytes_.data()) + from, length);
    }

    // A pose as the stream has it: the turn's three rows, each followed by its translation's number.
    Pose PoseOf()
    {
        Pose pose;
        for (std::size_t row = 0; row < 3; ++row)
        {
            for (std::size_t column = 0; column < 3; ++column)
            {
                pose.rotation[(row * 3) + column] = Take<float>();
            }
            pose.translation[row] = Take<float>();
        }
        return pose;
    }

    bool Failed() const
    {
        return failed_;
    }

  private:
    std::span<const std::byte> bytes_;
    std::size_t at_;
    bool failed_ = false;
};

class BinaryReader
{
  public:
    BinaryReader(std::span<const std::byte> stream, StaticPhysics &out) : stream_(stream), out_(out)
    {
    }

    // Returns false for a stream it cannot read whole.
    bool Run()
    {
        if (stream_.size() < kStreamHead || std::memcmp(stream_.data(), "NXUSTREAM", 9) != 0)
        {
            return false;
        }
        const std::uint32_t sdk = ReadAt<std::uint32_t>(stream_, 11).value_or(0);
        const auto *const found = std::ranges::find(kTypes, sdk, &BlockTypes::sdk);
        if (found == std::end(kTypes))
        {
            return false;
        }
        types_ = *found;
        const std::vector<Block> top = Children(kStreamHead, stream_.size());
        for (const Block &block : top)
        {
            Visit(block, 0);
        }
        return !top.empty() && !failed_;
    }

    // Each actor's userProperties: its record's index, then its shapes'.
    const std::vector<std::vector<std::int32_t>> &Records() const
    {
        return records_;
    }

  private:
    // The blocks in a body, found by their heads: the fields before the first, and between blocks, are skipped. A
    // head whose length does not fit the body is a stream cut short or damaged, which fails the read.
    std::vector<Block> Children(std::size_t from, std::size_t end)
    {
        std::vector<Block> blocks;
        const auto *bytes = reinterpret_cast<const std::uint8_t *>(stream_.data());
        for (std::size_t at = from; at + kBlockHead <= end;)
        {
            const std::uint8_t *hit = std::find(bytes + at, bytes + end - kBlockHead + 1, std::uint8_t{0xEF});
            at = static_cast<std::size_t>(hit - bytes);
            if (at + kBlockHead > end || !IsHead(at))
            {
                ++at;
                continue;
            }
            const std::uint32_t length = ReadAt<std::uint32_t>(stream_, at + 8).value_or(0);
            if (length < kBlockHead || length > end - at)
            {
                failed_ = true;
                return blocks;
            }
            blocks.push_back(Block{.type = ReadAt<std::uint32_t>(stream_, at + 4).value_or(0),
                                   .body = at + kBlockHead,
                                   .end = at + length});
            at += length;
        }
        return blocks;
    }

    // Returns whether the bytes at `at` begin and end a block's head as every head does.
    bool IsHead(std::size_t at) const
    {
        return ReadAt<std::uint32_t>(stream_, at) == kBlockMagic &&
               ReadAt<std::uint32_t>(stream_, at + 12) == kBlockEnd;
    }

    Cursor Body(const Block &block) const
    {
        return {stream_, block.body, block.end};
    }

    // Finds the actors and meshes under the blocks that hold them: the collection and its scene.
    void Visit(const Block &block, std::size_t depth)
    {
        if (block.type == types_.meshDesc)
        {
            ReadMesh(block);
        }
        else if (block.type == types_.actor)
        {
            ReadActor(block);
        }
        else if (depth < kMaxDepth)
        {
            for (const Block &child : Children(block.body, block.end))
            {
                Visit(child, depth + 1);
            }
        }
    }

    void ReadMesh(const Block &block)
    {
        Cursor head = Body(block);
        TriangleMesh &mesh = out_.meshes.emplace_back();
        mesh.id = head.String();
        meshIds_[mesh.id] = static_cast<std::int32_t>(out_.meshes.size() - 1);
        failed_ |= head.Failed();
        for (const Block &child : Children(block.body, block.end))
        {
            if (child.type == types_.simpleMesh)
            {
                failed_ |= !ReadPointsAndTriangles(child, mesh);
            }
        }
    }

    // An NxSimpleTriangleMesh: the points, the triangles' indices, and the flags that say how wide they are.
    bool ReadPointsAndTriangles(const Block &block, TriangleMesh &mesh) const
    {
        Cursor c = Body(block);
        const std::size_t size = block.end - block.body;
        const auto pointCount = c.Take<std::uint32_t>();
        if (c.Failed() || size < 12 || pointCount > (size - 12) / sizeof(Point))
        {
            return false;
        }
        for (std::uint32_t i = 0; i < pointCount; ++i)
        {
            Point point;
            point[0] = c.Take<float>();
            point[1] = c.Take<float>();
            point[2] = c.Take<float>();
            mesh.points.push_back(point);
        }
        const auto triangleCount = c.Take<std::uint32_t>();
        const std::uint32_t flags = ReadAt<std::uint32_t>(stream_, block.end - 4).value_or(0);
        const std::size_t width = (flags & kMeshFlag16Bit) != 0 ? 2 : 4;
        const std::size_t expected =
            12 + (std::size_t{pointCount} * sizeof(Point)) + (std::size_t{triangleCount} * 3 * width);
        if (c.Failed() || size != expected)
        {
            return false;
        }
        for (std::uint32_t i = 0; i < triangleCount; ++i)
        {
            std::array<std::uint32_t, 3> triangle{};
            for (std::uint32_t &index : triangle)
            {
                index = width == 2 ? c.Take<std::uint16_t>() : c.Take<std::uint32_t>();
            }
            mesh.triangles.push_back(triangle);
        }
        return !c.Failed();
    }

    // An NxActorDesc: its fields, then its shapes in order.
    void ReadActor(const Block &block)
    {
        Cursor c = Body(block);
        Actor &actor = out_.actors.emplace_back();
        actor.id = c.String();
        records_.push_back(RecordIndices(c.String()));
        actor.hasBody = c.Take<std::uint32_t>() != 0;
        actor.name = c.String();
        actor.globalPose = c.PoseOf();
        c.Skip(16 + 4 + 4); // a quaternion (0, 0, 0, 1) in every actor, the density, the flags
        actor.group = c.Take<std::uint32_t>();
        failed_ |= c.Failed();
        for (const Block &child : Children(block.body, block.end))
        {
            if (const std::optional<Kind> kind = KindOfBlock(child.type))
            {
                actor.shapes.push_back(ReadShape(child, *kind));
            }
            else
            {
                failed_ = true;
            }
        }
    }

    std::optional<Kind> KindOfBlock(std::uint32_t type) const
    {
        if (type == types_.box)
        {
            return Kind::Box;
        }
        if (type == types_.sphere)
        {
            return Kind::Sphere;
        }
        if (type == types_.capsule)
        {
            return Kind::Capsule;
        }
        if (type == types_.mesh)
        {
            return Kind::Mesh;
        }
        return std::nullopt;
    }

    // A shape block: its own size or mesh, then the NxShapeDesc block it holds.
    StaticShape ReadShape(const Block &block, Kind kind)
    {
        StaticShape shape;
        shape.kind = kind;
        Cursor c = Body(block);
        switch (kind)
        {
        case Kind::Box:
            shape.dimensions = {c.Take<float>(), c.Take<float>(), c.Take<float>()};
            break;
        case Kind::Sphere:
            shape.radius = c.Take<float>();
            break;
        case Kind::Capsule:
            shape.radius = c.Take<float>();
            shape.height = c.Take<float>();
            break;
        default: {
            const auto found = meshIds_.find(c.String());
            shape.mesh = found == meshIds_.end() ? -1 : found->second;
            break;
        }
        }
        failed_ |= c.Failed();
        for (const Block &child : Children(block.body, block.end))
        {
            if (child.type == types_.shapeDesc)
            {
                ReadShapeDesc(child, shape);
            }
        }
        return shape;
    }

    void ReadShapeDesc(const Block &block, StaticShape &shape)
    {
        Cursor c = Body(block);
        c.String(); // userProperties
        shape.name = c.String();
        shape.localPose = c.PoseOf();
        c.Skip(16 + 4); // a quaternion (0, 0, 0, 1) in every shape, the shape flags
        shape.group = c.Take<std::uint32_t>();
        failed_ |= c.Failed();
        for (const Block &child : Children(block.body, block.end))
        {
            if (child.type == types_.groupsMask)
            {
                Cursor mask = Body(child);
                for (std::uint32_t &bits : shape.groupsMask)
                {
                    bits = mask.Take<std::uint32_t>();
                }
                failed_ |= mask.Failed();
            }
        }
    }

    std::span<const std::byte> stream_;
    StaticPhysics &out_;
    BlockTypes types_;
    bool failed_ = false;
    std::map<std::string, std::int32_t, std::less<>> meshIds_;
    std::vector<std::vector<std::int32_t>> records_;
};

// Reads the actors and meshes of a binary stream into out, which keeps its records and nothing of the stream's if
// the stream is not one this reads.
void ReadBinary(std::span<const std::byte> stream, StaticPhysics &out)
{
    StaticPhysics read;
    BinaryReader reader(stream, read);
    if (!reader.Run())
    {
        return;
    }
    out.meshes = std::move(read.meshes);
    out.actors = std::move(read.actors);
    out.binary = true;
    Link(out, reader.Records());
}

// The records after the stream; false if they do not end the bytes exactly.
bool ReadRecords(std::span<const std::byte> bytes, std::size_t at, StaticPhysics &out)
{
    const std::optional<std::uint32_t> actors = ReadAt<std::uint32_t>(bytes, at);
    if (!actors || *actors > (bytes.size() - at - 4) / kActorRecordSize)
    {
        return false;
    }
    at += 4;
    for (std::uint32_t i = 0; i < *actors; ++i, at += kActorRecordSize)
    {
        out.actorRecords.push_back({.first = ReadAt<std::int32_t>(bytes, at).value_or(-1),
                                    .second = ReadAt<std::int32_t>(bytes, at + 4).value_or(0),
                                    .room = ReadAt<std::int32_t>(bytes, at + 8).value_or(-1),
                                    .sound = ReadAt<std::int32_t>(bytes, at + 12).value_or(0)});
    }
    const std::optional<std::uint32_t> shapes = ReadAt<std::uint32_t>(bytes, at);
    if (!shapes || *shapes > (bytes.size() - at - 4) / kShapeRecordSize)
    {
        return false;
    }
    at += 4;
    for (std::uint32_t i = 0; i < *shapes; ++i, at += kShapeRecordSize)
    {
        out.shapeRecords.push_back(
            {.words = {ReadAt<std::uint32_t>(bytes, at).value_or(0), ReadAt<std::uint32_t>(bytes, at + 4).value_or(0),
                       ReadAt<std::uint32_t>(bytes, at + 8).value_or(0)}});
    }
    return at == bytes.size();
}

// --- the .phy

Point PointOf(const std::vector<float> &floats)
{
    return floats.size() >= 3 ? Point{floats[0], floats[1], floats[2]} : Point{};
}

Shape ShapeOf(const gff4::Struct &shap, const std::wstring &node, std::uint32_t objectType)
{
    Shape shape;
    shape.name = shap.String(kShapeName).value_or(L"");
    shape.node = node;
    shape.kind = static_cast<Kind>(shap.Get<std::uint32_t>(kShapeType).value_or(0));
    const std::vector<float> rotation = shap.Floats(kShapeRotation);
    if (rotation.size() == 4)
    {
        shape.rotation = {rotation[0], rotation[1], rotation[2], rotation[3]};
    }
    shape.position = PointOf(shap.Floats(kShapePosition));
    shape.mask = MaskOf(shap);
    shape.fadeable = shap.Get<std::uint8_t>(kFadeable).value_or(0) != 0;
    shape.objectType = objectType;
    // For an emitter attached to the owner (DAOLib #213; dev/EFFECTS.md, the Spirit of Valor's
    // ghost): it spawns on the shapes that allow it, weighted by their volume.
    shape.allowEmitterSpawn = shap.Get<std::uint8_t>(kAllowEmitterSpawn).value_or(0) != 0;
    shape.volume = shap.Get<float>(kShapeVolume).value_or(0.0F);
    if (const std::optional<gff4::Struct> size = shap.Child(kTypeStruct))
    {
        shape.dimensions = PointOf(size->Floats(kBoxDim));
        shape.radius = size->Get<float>(kRadius).value_or(0.0F);
        shape.height = size->Get<float>(kHeight).value_or(0.0F);
        if (shape.kind == Kind::Mesh)
        {
            shape.mesh = CookedMeshOf(size->ListBytes(kCookedStream, gff4::Type::U8)).value_or(TriangleMesh{});
        }
    }
    return shape;
}

void Walk(const gff4::Struct &node, const std::wstring &name, std::uint32_t objectType, std::vector<Shape> &out)
{
    for (const gff4::Struct &child : node.Structs(kChildren))
    {
        const std::string &label = child.Label();
        if (label == "shap")
        {
            out.push_back(ShapeOf(child, name, objectType));
            continue;
        }
        const std::optional<std::wstring> own = child.String(kMmhName);
        const std::uint32_t type = label == "cobj" ? child.Get<std::uint32_t>(kObjType).value_or(0) : objectType;
        Walk(child, own ? *own : name, type, out);
    }
}

} // namespace

// A .phy's mesh shape (DAOLib #275, read 2026-10-30 for DAOParagonEngine #334): its MMHShapeTypeStruct is
// an mshs (MMHShapeMeshShapeFlags, MMHShapeMeshHeightFieldAxis and Extent, MMHShapeCookedDataStream), the
// stream a list of bytes: PhysX 2.x's own cooked NxTriangleMesh. The exe keeps the bytes as it reads the
// mshs (GraphicsStructures::ReadPHYMeshShape, ID 9419, 0x0059D8F0, its 0x17BD at 0x0059DAFA, copied by 0x006AD590) and
// PhysX loads them. The stream is "NXS" 1, "MESH", its version (1), its flags, the convex edge threshold (f32), the
// height field's vertical axis (255 for none, or 2) and extent (f32), the counts of points and of triangles, then the
// points (three f32 each) and the triangles' indices, a byte each with flag 0x8, two with 0x10, four with neither; what
// follows (a face remap with 0x2, the collision tree "OPC", "HBM") is the engine's for its queries. Over the install's
// 17,763 .phy, 7,005 mesh shapes in 4,671 files, every stream read so, its flags 8, 10 or 18, every index below its
// count of points; the largest lak250d_9_0's, 22,457 triangles. Of placeable_types' 525 rows with a model, 18 have a
// mesh shape.
std::optional<TriangleMesh> CookedMeshOf(std::span<const std::byte> stream)
{
    constexpr std::array<char, 8> kMagic{'N', 'X', 'S', 1, 'M', 'E', 'S', 'H'};
    constexpr std::uint32_t kByteIndices = 0x8;
    constexpr std::uint32_t kShortIndices = 0x10;
    constexpr std::size_t kCounts = 28; // after the magic, the version, the flags and the three height-field words
    if (stream.size() < kCounts + 8 || std::memcmp(stream.data(), kMagic.data(), kMagic.size()) != 0 ||
        ReadAt<std::uint32_t>(stream, 8) != 1U)
    {
        return std::nullopt;
    }
    const std::uint32_t flags = ReadAt<std::uint32_t>(stream, 12).value_or(0);
    const std::uint32_t points = ReadAt<std::uint32_t>(stream, kCounts).value_or(0);
    const std::uint32_t triangles = ReadAt<std::uint32_t>(stream, kCounts + 4).value_or(0);
    std::size_t width = 4;
    if ((flags & kByteIndices) != 0)
    {
        width = 1;
    }
    else if ((flags & kShortIndices) != 0)
    {
        width = 2;
    }
    const std::size_t pointsAt = kCounts + 8;
    if ((stream.size() - pointsAt) / 12 < points)
    {
        return std::nullopt;
    }
    const std::size_t indicesAt = pointsAt + (static_cast<std::size_t>(points) * 12);
    if ((stream.size() - indicesAt) / (3 * width) < triangles)
    {
        return std::nullopt;
    }
    TriangleMesh mesh;
    mesh.points.reserve(points);
    for (std::size_t i = 0; i < points; ++i)
    {
        const std::size_t at = pointsAt + (i * 12);
        mesh.points.push_back({ReadAt<float>(stream, at).value_or(0.0F), ReadAt<float>(stream, at + 4).value_or(0.0F),
                               ReadAt<float>(stream, at + 8).value_or(0.0F)});
    }
    const auto index = [&](std::size_t n) -> std::uint32_t {
        const std::size_t at = indicesAt + (n * width);
        if (width == 1)
        {
            return std::to_integer<std::uint32_t>(stream[at]);
        }
        if (width == 2)
        {
            return ReadAt<std::uint16_t>(stream, at).value_or(0);
        }
        return ReadAt<std::uint32_t>(stream, at).value_or(0);
    };
    mesh.triangles.reserve(triangles);
    for (std::size_t t = 0; t < triangles; ++t)
    {
        mesh.triangles.push_back({index(3 * t), index((3 * t) + 1), index((3 * t) + 2)});
    }
    return mesh;
}

Pose Compose(const Pose &outer, const Pose &local)
{
    Pose out;
    for (std::size_t row = 0; row < 3; ++row)
    {
        for (std::size_t column = 0; column < 3; ++column)
        {
            float sum = 0;
            for (std::size_t k = 0; k < 3; ++k)
            {
                sum += outer.rotation[(row * 3) + k] * local.rotation[(k * 3) + column];
            }
            out.rotation[(row * 3) + column] = sum;
        }
    }
    out.translation = Apply(outer, local.translation);
    return out;
}

Point Apply(const Pose &pose, const Point &point)
{
    Point out{};
    for (std::size_t row = 0; row < 3; ++row)
    {
        out[row] = (pose.rotation[row * 3] * point[0]) + (pose.rotation[(row * 3) + 1] * point[1]) +
                   (pose.rotation[(row * 3) + 2] * point[2]) + pose.translation[row];
    }
    return out;
}

std::optional<StaticPhysics> StaticPhysicsOf(std::span<const std::byte> bytes)
{
    const std::optional<std::uint32_t> total = ReadAt<std::uint32_t>(bytes, 0);
    const std::optional<std::uint32_t> length = ReadAt<std::uint32_t>(bytes, 4);
    if (!total || !length || *total != bytes.size() || *length > bytes.size() - 8)
    {
        return std::nullopt;
    }
    StaticPhysics out;
    if (!ReadRecords(bytes, 8 + std::size_t{*length}, out))
    {
        return std::nullopt;
    }
    const std::string_view stream(reinterpret_cast<const char *>(bytes.data()) + 8, *length);
    out.xml = Trimmed(stream).starts_with("<NXUSTREAM2>");
    if (out.xml)
    {
        Reader reader(stream, out);
        reader.Run();
        Link(out, reader.Records());
    }
    else
    {
        ReadBinary(bytes.subspan(8, *length), out);
    }
    return out;
}

std::uint32_t MaskOf(const gff4::Struct &shap)
{
    // 0x00589DB0, its flags read from 0x00589F99 to 0x0058A20F in this order: All makes every bit set, None is
    // read and left, Effects and Waypoints are not read.
    const auto flag = [&shap](std::uint32_t label) { return shap.Get<std::uint8_t>(label).value_or(0) != 0; };
    std::uint32_t mask = flag(kMaskAll) ? kAll : 0;
    static constexpr std::pair<std::uint32_t, std::uint32_t> kFlags[] = {
        {kMaskItems, kItems},
        {kMaskCreatures, kCreatures},
        {kMaskPlaceables, kPlaceables},
        {kMaskTriggers, kTriggers},
        {kMaskStaticGeometry, kStaticGeometry},
        {kMaskNonwalkable, kNonwalkable},
        {kMaskWalkable, kWalkable},
        {kMaskWater, kWater},
        {kMaskTerrainWall, kTerrainWall},
    };
    for (const auto &[label, bit] : kFlags)
    {
        if (flag(label))
        {
            mask |= bit;
        }
    }
    if (mask != 0)
    {
        mask |= kAny;
    }
    if (!flag(kFadeable) && (mask & kStaticGeometry) != 0)
    {
        mask |= kNotFadeable;
    }
    return mask;
}

// A model .phy shape's pose (DAOLib #264, dev/COLLISION.md section 2, read 2026-10-25 by
// paragon-agent-2 and lib-agent-2). A capsule's prototype (CapsuleShapePrototype 0x005AF440, its
// radius and height set by 0x005AF750 and 0x005AF7E0) carries an inner pose, a turn of -pi/2 about
// x and the translation (0, 0, r + h/2), which 0x0081B420 composes inside the file's pose (file x
// inner, the inner first) for its NxCapsuleShapeDesc (0x0081F540); PhysX's capsule lies along its
// own y, so the capsule stands along the file frame's z, from its position up. A box's and a
// sphere's prototypes carry none. The actor is posed by its .mmh node's world matrix, the .phy's
// node overlaying the .mmh's of its name (CreateActor, PhysicsActor::Create from node +0x5C), the
// shapes under it keeping their own poses; a kinematic actor (cobj type 1, a door) follows its
// node's animated matrix through SetGlobalPose, unscaled (0f567fd's reading). The level's static
// capsules come from NXU's stream with their localPose as written and need none of this.
Pose LocalPoseOf(const Shape &shape)
{
    Pose own = PoseOf(shape.rotation, shape.position);
    if (shape.kind == Kind::Capsule)
    {
        constexpr float kHalfRoot2 = 0.70710678F;
        own = Compose(own, PoseOf({-kHalfRoot2, 0, 0, kHalfRoot2}, {0, 0, shape.radius + (shape.height / 2)}));
    }
    return Compose(shape.frame, own);
}

std::vector<Shape> ShapesOf(const gff4::File &phy, const model::Hierarchy &model)
{
    std::vector<Shape> shapes = ShapesOf(phy);
    for (Shape &shape : shapes)
    {
        // The first node of the name in the file's order, its parents' poses composed from the root
        // down, unscaled as the engine poses the actor.
        const auto found =
            std::ranges::find_if(model.nodes, [&](const model::Node &node) { return node.name == shape.node; });
        if (found == model.nodes.end())
        {
            continue;
        }
        std::vector<const model::Node *> chain;
        for (int at = static_cast<int>(found - model.nodes.begin());
             at >= 0 && std::cmp_less(at, model.nodes.size()) && chain.size() <= model.nodes.size();
             at = model.nodes[static_cast<std::size_t>(at)].parent)
        {
            chain.push_back(&model.nodes[static_cast<std::size_t>(at)]);
        }
        Pose frame;
        for (auto node = chain.rbegin(); node != chain.rend(); ++node)
        {
            frame = Compose(frame, PoseOf((*node)->rotation, (*node)->translation));
        }
        shape.frame = frame;
    }
    return shapes;
}

std::vector<Shape> ShapesOf(const gff4::File &phy)
{
    std::vector<Shape> out;
    const std::optional<gff4::Struct> root = phy.Root();
    if (phy.Type() != "PHY" || !root)
    {
        return out;
    }
    Walk(*root, root->String(kMmhName).value_or(L""), 0, out);
    return out;
}

std::uint32_t MaskOf(std::span<const Shape> shapes)
{
    // PhysicsActor 0x0081E6C0, by PhysicsObject slot 20 at model-ready (0x0074F7A0).
    std::uint32_t mask = 0;
    for (const Shape &shape : shapes)
    {
        mask |= shape.mask;
    }
    return mask;
}

// The overlap query (DAOLib #233), read 2026-10-22 (dev/COLLISION.md,
// section 5). SetPosition's snap (0x006B1790) asks 0x006B1600 whether the
// creature's controller capsule, stood at the new place, overlaps anything:
// `Physics::PhysicsScene::OverlapCapsule` (0x0082EC20) hands PhysX's
// overlapCapsuleShapes a capsule from (x, y, c - h/2) to (x, y, c + h/2),
// c the feet's z plus the creature's +0x784, h and the radius the
// controller's (its slots +0x6C and +0x64), with every shape type, no group
// left out and the filter of the rays: a shape is met when its bits0 and the
// mask 0x2011134 share a bit. It answers true for any shape met. A mesh
// shape counts only after a second test of its own (the shape's slot +0xAC,
// not identified; taken here as its triangles touched). Not here: the
// creatures' controllers, which carry bits0 0x10 and are in the mask; the
// engine leaves out the mover's own, whose id it puts in the query's
// exclusion list (dev/COLLISION.md, section 5; corrected 2026-10-22 by
// lib-agent-2), so a caller adds the others' and not the mover's.
Pose PoseOf(const std::array<float, 4> &rotation, const Point &position)
{
    Pose pose;
    pose.translation = position;
    const float length = std::sqrt((rotation[0] * rotation[0]) + (rotation[1] * rotation[1]) +
                                   (rotation[2] * rotation[2]) + (rotation[3] * rotation[3]));
    if (length < 1e-6F)
    {
        return pose;
    }
    const float x = rotation[0] / length;
    const float y = rotation[1] / length;
    const float z = rotation[2] / length;
    const float w = rotation[3] / length;
    pose.rotation = {1 - (2 * ((y * y) + (z * z))), 2 * ((x * y) - (z * w)),       2 * ((x * z) + (y * w)),
                     2 * ((x * y) + (z * w)),       1 - (2 * ((x * x) + (z * z))), 2 * ((y * z) - (x * w)),
                     2 * ((x * z) - (y * w)),       2 * ((y * z) + (x * w)),       1 - (2 * ((x * x) + (y * y)))};
    return pose;
}

Capsule CreatureCapsule(const Point &feet, float radius, float height, float centreAbove)
{
    const float centre = feet[2] + centreAbove;
    return Capsule{{feet[0], feet[1], centre - (height * 0.5F)}, {feet[0], feet[1], centre + (height * 0.5F)}, radius};
}

namespace
{

// A vector turned by a pose's turn.
Point Turn(const Pose &pose, const Point &v)
{
    const auto &m = pose.rotation;
    return {(m[0] * v[0]) + (m[1] * v[1]) + (m[2] * v[2]), (m[3] * v[0]) + (m[4] * v[1]) + (m[5] * v[2]),
            (m[6] * v[0]) + (m[7] * v[1]) + (m[8] * v[2])};
}

// A vector of the level in a pose's own space: the turn's transpose, a turn's inverse.
Point Unturn(const Pose &pose, const Point &v)
{
    Point out{};
    for (std::size_t column = 0; column < 3; ++column)
    {
        out[column] =
            (pose.rotation[column] * v[0]) + (pose.rotation[3 + column] * v[1]) + (pose.rotation[6 + column] * v[2]);
    }
    return out;
}

// A point of the level in a pose's own space.
Point Unapply(const Pose &pose, const Point &point)
{
    return Unturn(pose,
                  {point[0] - pose.translation[0], point[1] - pose.translation[1], point[2] - pose.translation[2]});
}

bool MeshOverlaps(const Capsule &capsule, const TriangleMesh &mesh, const Pose &pose)
{
    const Capsule local{Unapply(pose, capsule.p0), Unapply(pose, capsule.p1), capsule.radius};
    return std::ranges::any_of(mesh.triangles, [&](const std::array<std::uint32_t, 3> &indices) {
        return indices[0] < mesh.points.size() && indices[1] < mesh.points.size() && indices[2] < mesh.points.size() &&
               core::Overlaps(local,
                              Triangle{mesh.points[indices[0]], mesh.points[indices[1]], mesh.points[indices[2]]});
    });
}

} // namespace

// The camera's clearance test (DAOLib #323): CameraRig::IsSphereClear 0x006C28B0 asks
// World::OverlapSphereNearest 0x006493E0, which asks the scene's slot +0x30,
// PhysicsScene::OverlapSphere 0x0082E980, a 0.25 m sphere under mask 0x1024 tested against each
// shape's bits0 as the capsule's query is (dev/COLLISION.md section 5; DAOParagonEngine #336).
Capsule SphereAt(const Point &centre, float radius)
{
    return Capsule{centre, centre, radius};
}

bool Overlaps(const Capsule &capsule, Kind kind, const Point &dimensions, float radius, float height, const Pose &pose)
{
    switch (kind)
    {
    case Kind::Sphere:
        return core::Overlaps(capsule, Capsule{pose.translation, pose.translation, radius});
    case Kind::Capsule:
        return core::Overlaps(capsule,
                              Capsule{Apply(pose, {0, -height * 0.5F, 0}), Apply(pose, {0, height * 0.5F, 0}), radius});
    case Kind::Box:
        return core::Overlaps(Capsule{Unapply(pose, capsule.p0), Unapply(pose, capsule.p1), capsule.radius},
                              dimensions);
    default:
        return false;
    }
}

namespace
{

// Whether some triangle of a placed mesh meets a box of the level, along its axes.
bool MeshMeetsBox(const TriangleMesh &mesh, const Pose &pose, const Point &centre, const Point &halfExtents)
{
    return std::ranges::any_of(mesh.triangles, [&](const std::array<std::uint32_t, 3> &indices) {
        return indices[0] < mesh.points.size() && indices[1] < mesh.points.size() && indices[2] < mesh.points.size() &&
               core::Overlaps(Triangle{Apply(pose, mesh.points[indices[0]]), Apply(pose, mesh.points[indices[1]]),
                                       Apply(pose, mesh.points[indices[2]])},
                              centre, halfExtents);
    });
}

// Whether a level's shape a mask meets is met: a mesh by `meshMet(mesh, pose)`, any other kind by the capsule.
template <class MeshMet>
bool AnyShapeMet(const StaticPhysics &physics, const Capsule &capsule, std::uint32_t mask, MeshMet meshMet)
{
    for (const auto &actor : physics.actors)
    {
        for (const auto &shape : actor.shapes)
        {
            if (!Meets(shape.groupsMask[0], mask))
            {
                continue;
            }
            const Pose pose = Compose(actor.globalPose, shape.localPose);
            const bool met = shape.kind == Kind::Mesh
                                 ? shape.mesh >= 0 && static_cast<std::size_t>(shape.mesh) < physics.meshes.size() &&
                                       meshMet(physics.meshes[static_cast<std::size_t>(shape.mesh)], pose)
                                 : Overlaps(capsule, shape.kind, shape.dimensions, shape.radius, shape.height, pose);
            if (met)
            {
                return true;
            }
        }
    }
    return false;
}

} // namespace

// The capsule query's mesh test (DAOLib #345, Paragon #551; read 2026-11-27 by lib-agent, the call identified
// by the DAODecomp byte-matched build): PhysicsScene::OverlapCapsule (0x0082EC20) asks
// NxScene::overlapCapsuleShapes with accurateCollision 1 (`push 1` at 0x0082EDB3), so PhysX's report takes a
// mesh by its triangles [I for PhysX's inside]. It then counts a reported shape of type 6 (NX_SHAPE_MESH) only
// where the shape's slot +0xAC, NxTriangleMeshShape::overlapAABBTriangles with flags 3 (world space, first
// contact), finds a triangle in a box (0x0082EF16-0x0082EF3C). The box is made before the loop
// (0x0082EDE5-0x0082EEC9): centre (p0 + p1) / 2 (0x004D47E0, times one over 2.0), half sizes (radius, radius, p1.z -
// p0.z), so it reaches p1.z - p0.z above and below the centre where the capsule reaches half that plus the radius. A
// squat capsule's lower cap can touch a floor its box does not reach. PhysicsScene::OverlapSphere (0x0082E980) has no
// such second test: OverlapsSphere is PhysX's answer alone.
bool Overlaps(const StaticPhysics &physics, const Capsule &capsule, std::uint32_t mask)
{
    const Point centre{(capsule.p0[0] + capsule.p1[0]) * 0.5F, (capsule.p0[1] + capsule.p1[1]) * 0.5F,
                       (capsule.p0[2] + capsule.p1[2]) * 0.5F};
    const Point half{capsule.radius, capsule.radius, capsule.p1[2] - capsule.p0[2]};
    return AnyShapeMet(physics, capsule, mask, [&](const TriangleMesh &mesh, const Pose &pose) {
        return MeshOverlaps(capsule, mesh, pose) && MeshMeetsBox(mesh, pose, centre, half);
    });
}

bool OverlapsSphere(const StaticPhysics &physics, const Point &centre, float radius, std::uint32_t mask)
{
    const Capsule sphere = SphereAt(centre, radius);
    return AnyShapeMet(physics, sphere, mask,
                       [&](const TriangleMesh &mesh, const Pose &pose) { return MeshOverlaps(sphere, mesh, pose); });
}

bool Overlaps(std::span<const Shape> shapes, const Pose &placed, const Capsule &capsule, std::uint32_t mask)
{
    return std::ranges::any_of(shapes, [&](const Shape &shape) {
        return Meets(shape.mask, mask) && Overlaps(capsule, shape.kind, shape.dimensions, shape.radius, shape.height,
                                                   Compose(placed, LocalPoseOf(shape)));
    });
}

// The capsule sweep (DAOLib #238, dev/COLLISION.md section 6, read 2026-10-22):
// Physics::PhysicsScene::SweepCapsule (0x0082F600) moves a capsule from p0 by
// p1 - p0 through NxScene::linearCapsuleSweep (slot +0x1E0) with flags 0xB,
// NX_SF_ALL_HITS among them, the ray's filter (a shape is hit when its bits0
// shares a bit with the mask) and no group left out. It turns each
// NxSweepQueryHit into a record of the hit's point and normal, the query's
// mask and the shape's object, in the order the report gave them and
// unsorted. The swept shape is the capsule from the start to the start plus
// (0, 0, 0.1) (the float at 0x00AE7BD8, added at 0x0082F6AE) with the
// caller's radius. SweepAll is that list, one hit a shape; the t is ours,
// the engine's records do not carry it.

namespace
{

// A hit found in a shape's own space, in the level's.
SweepHit PlacedHit(const Pose &pose, const SweepHit &local)
{
    return SweepHit{local.t, Apply(pose, local.point), Turn(pose, local.normal), local.startsInside};
}

// A mesh's earliest touch, its triangles in the mesh's own space and the hit back in the level's.
std::optional<SweepHit> MeshSweep(const Capsule &capsule, const Point &motion, const TriangleMesh &mesh,
                                  const Pose &pose)
{
    const Capsule local{Unapply(pose, capsule.p0), Unapply(pose, capsule.p1), capsule.radius};
    const Point localMotion = Unturn(pose, motion);
    std::optional<SweepHit> earliest;
    for (const auto &indices : mesh.triangles)
    {
        if (indices[0] >= mesh.points.size() || indices[1] >= mesh.points.size() || indices[2] >= mesh.points.size())
        {
            continue;
        }
        const auto hit = core::Sweep(
            local, localMotion, Triangle{mesh.points[indices[0]], mesh.points[indices[1]], mesh.points[indices[2]]});
        if (hit && (!earliest || hit->t < earliest->t))
        {
            earliest = hit;
        }
    }
    if (!earliest)
    {
        return std::nullopt;
    }
    return PlacedHit(pose, *earliest);
}

} // namespace

std::optional<SweepHit> Sweep(const Capsule &capsule, const Point &motion, Kind kind, const Point &dimensions,
                              float radius, float height, const Pose &pose)
{
    switch (kind)
    {
    case Kind::Sphere:
        return core::Sweep(capsule, motion, Capsule{pose.translation, pose.translation, radius});
    case Kind::Capsule:
        return core::Sweep(capsule, motion,
                           Capsule{Apply(pose, {0, -height * 0.5F, 0}), Apply(pose, {0, height * 0.5F, 0}), radius});
    case Kind::Box: {
        // In the box's own space, where it is centred and square to the axes; the hit comes back out of it.
        const auto local = core::Sweep(Capsule{Unapply(pose, capsule.p0), Unapply(pose, capsule.p1), capsule.radius},
                                       Unturn(pose, motion), dimensions);
        if (!local)
        {
            return std::nullopt;
        }
        return PlacedHit(pose, *local);
    }
    default:
        return std::nullopt;
    }
}

Capsule SweptCapsule(const Point &from, float radius)
{
    return Capsule{from, {from[0], from[1], from[2] + 0.1F}, radius};
}

std::vector<ShapeHit> SweepAll(const StaticPhysics &physics, const Capsule &capsule, const Point &motion,
                               std::uint32_t mask)
{
    std::vector<ShapeHit> hits;
    for (std::size_t a = 0; a < physics.actors.size(); ++a)
    {
        const Actor &actor = physics.actors[a];
        for (std::size_t s = 0; s < actor.shapes.size(); ++s)
        {
            const StaticShape &shape = actor.shapes[s];
            if (!Meets(shape.groupsMask[0], mask))
            {
                continue;
            }
            const Pose pose = Compose(actor.globalPose, shape.localPose);
            std::optional<SweepHit> hit;
            if (shape.kind != Kind::Mesh)
            {
                hit = Sweep(capsule, motion, shape.kind, shape.dimensions, shape.radius, shape.height, pose);
            }
            else if (shape.mesh >= 0 && static_cast<std::size_t>(shape.mesh) < physics.meshes.size())
            {
                hit = MeshSweep(capsule, motion, physics.meshes[static_cast<std::size_t>(shape.mesh)], pose);
            }
            if (hit)
            {
                hits.push_back(ShapeHit{*hit, shape.groupsMask[0], static_cast<std::int32_t>(a), actor.room,
                                        static_cast<std::int32_t>(s)});
            }
        }
    }
    return hits;
}

std::vector<ShapeHit> SweepAll(std::span<const Shape> shapes, const Pose &placed, const Capsule &capsule,
                               const Point &motion, std::uint32_t mask)
{
    std::vector<ShapeHit> hits;
    for (std::size_t s = 0; s < shapes.size(); ++s)
    {
        const Shape &shape = shapes[s];
        if (!Meets(shape.mask, mask))
        {
            continue;
        }
        const auto hit = Sweep(capsule, motion, shape.kind, shape.dimensions, shape.radius, shape.height,
                               Compose(placed, LocalPoseOf(shape)));
        if (hit)
        {
            hits.push_back(ShapeHit{*hit, shape.mask, -1, -1, static_cast<std::int32_t>(s)});
        }
    }
    return hits;
}

// The explore camera's wrapper 0x006490B0 (dev/COLLISION.md section 6, read
// 2026-10-22): it takes the record whose hit point is nearest to p0 (mode 0)
// or the farthest (mode 1), the first record seeding the choice and the loop
// from the second replacing it on a strictly nearer (or farther) point, so a
// tie keeps the earlier; an empty list, or a NaN in the point or normal,
// answers false. It returns point + normal * radius (0x0064931F-0x00649364).
std::optional<Point> PickedCentre(std::span<const ShapeHit> hits, const Point &start, float radius, Pick pick)
{
    if (hits.empty())
    {
        return std::nullopt;
    }
    auto squared = [&](const ShapeHit &h) {
        float sum = 0;
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            const float d = h.hit.point[axis] - start[axis];
            sum += d * d;
        }
        return sum;
    };
    const ShapeHit *chosen = hits.data();
    float chosenDistance = squared(*chosen);
    for (const ShapeHit &candidate : hits.subspan(1))
    {
        const float distance = squared(candidate);
        if (pick == Pick::Nearest ? distance < chosenDistance : distance > chosenDistance)
        {
            chosen = &candidate;
            chosenDistance = distance;
        }
    }
    Point centre{};
    for (std::size_t axis = 0; axis < 3; ++axis)
    {
        if (std::isnan(chosen->hit.point[axis]) || std::isnan(chosen->hit.normal[axis]))
        {
            return std::nullopt;
        }
        centre[axis] = chosen->hit.point[axis] + (chosen->hit.normal[axis] * radius);
    }
    return centre;
}

} // namespace dao::core::collision
