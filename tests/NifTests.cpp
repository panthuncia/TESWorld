// The tests check with assert, so it stays on in every configuration.
#undef NDEBUG

#include "tesworld/Nif.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <sstream>

#include <NifFile.hpp>
#include <bhk.hpp>

using namespace tesworld;
using namespace tesworld::nif;

namespace
{
	bool Near(float a, float b, float tolerance = 1e-3f) { return std::abs(a - b) <= tolerance; }

	OutShape Quad(std::string a_name, float a_z)
	{
		OutShape shape;
		shape.name = std::move(a_name);
		shape.positions = { { 0, 0, a_z }, { 100, 0, a_z }, { 0, 100, a_z }, { 100, 100, a_z } };
		shape.normals = { { 0, 0, 1 }, { 0, 0, 1 }, { 0, 0, 1 }, { 0, 0, 1 } };
		shape.uvs = { { 0, 1 }, { 1, 1 }, { 0, 0 }, { 1, 0 } };
		shape.colors = { { 1, 0, 0, 1 }, { 0, 1, 0, 1 }, { 0, 0, 1, 1 }, { 1, 1, 1, 0.5f } };
		shape.indices = { 0, 1, 2, 2, 1, 3 };
		shape.shader.flags1 = 0x80000300u;
		shape.shader.flags2 = 0x25u;
		shape.shader.textures[0] = "textures\\lod\\rock.dds";
		shape.shader.textures[1] = "textures\\lod\\rock_n.dds";
		return shape;
	}

	std::vector<std::uint8_t> Saved(nifly::NifFile& a_nif)
	{
		std::ostringstream output(std::ios::binary);
		assert(a_nif.Save(output) == 0);
		const auto text = output.str();
		return { text.begin(), text.end() };
	}

	Curve CurveOf(Curve::Kind a_kind, std::vector<float> a_values)
	{
		Curve curve{ .kind = a_kind, .stop = static_cast<float>(a_values.size() - 1) };
		for (std::size_t i = 0; i < a_values.size(); ++i) curve.keys.push_back({ .time = static_cast<float>(i), .value = { a_values[i] } });
		return curve;
	}

	void TestCurves()
	{
		const auto at = [](const Curve& a_curve, float a_time) { return a_curve.At(a_time)[0]; };
		const auto steps = CurveOf(Curve::Kind::Step, { 0, 1, 3 }), line = CurveOf(Curve::Kind::Linear, { 0, 1, 3 });
		assert(at(steps, 0.9f) == 0 && at(steps, 1.0f) == 1 && at(steps, 1.9f) == 1 && at(steps, 9) == 3 && at(steps, -9) == 0);
		assert(Near(at(line, 0.5f), 0.5f) && Near(at(line, 1.25f), 1.5f) && at(line, -1) == 0 && at(line, 5) == 3);
		// Along its keys' tangents: up out of one key and down into the next, for the whole way between them.
		auto bent = CurveOf(Curve::Kind::Smooth, { 0, 0 });
		bent.keys[0].out[0] = 4;
		bent.keys[1].in[0] = -4;
		assert(Near(at(bent, 0.5f), 1) && Near(at(bent, 0.25f), 0.75f) && at(bent, 1) == 0);
		bent.keys[1].time = 10;
		assert(Near(at(bent, 5), 1));
		// Four points of a B-spline are a Bezier's. A straight run of them where the curve has them evenly is a line.
		assert(Near(at(CurveOf(Curve::Kind::Spline, { 1, 5, 2, 7 }), 1.5f), (1 + 3 * 5 + 3 * 2 + 7) / 8.0f));
		const auto spline = CurveOf(Curve::Kind::Spline, { 0, 1 / 3.0f, 1, 2, 3, 11 / 3.0f, 4 });
		for (float time = 0; time <= 6; time += 0.25f) assert(Near(at(spline, time), time / 6 * 4));
		// From one end of a turn to the other the short way, evenly.
		const auto half = std::sqrt(0.5f);
		const Curve turn{ .turns = true, .keys = { { .time = 0, .value = { 1, 0, 0, 0 } }, { .time = 1, .value = { -half, 0, 0, -half } } } };
		const auto third = turn.At(1 / 3.0f);
		assert(Near(third[0], std::cos(0.2617994f)) && Near(third[3], std::sin(0.2617994f)));

		const Timing round{ .start = 1, .stop = 3, .cycle = Cycle::Loop };
		assert(Near(round.At(1.5), 1.5f) && Near(round.At(3.5), 1.5f) && Near(round.At(0), 2) && round.Seconds() == 2);
		const Timing back{ .start = 0, .stop = 2, .frequency = 2, .cycle = Cycle::Reverse };
		assert(Near(back.At(0.5), 1) && Near(back.At(1.25), 1.5f) && Near(back.At(2.25), 0.5f) && back.Seconds() == 2);
		const Timing once{ .start = 0, .stop = 2, .phase = 0.5f, .backwards = true };
		assert(Near(once.At(0), 1.5f) && once.At(9) == 0);
	}

	// The writer makes neither skinned shapes nor effects, so nifly does.
	void TestPosing()
	{
		nifly::NifFile nif;
		nif.Create(nifly::NiVersion::getSSE());
		nifly::MatTransform hip, hand;
		hip.translation = { 0, 0, 50 };
		hand.translation = { 20, 0, 0 };
		auto* parent = nif.AddNode("Hip", hip);
		auto* child = nif.AddNode("Hand", hand, parent);
		const std::vector<nifly::Vector3> positions{ { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 } }, normals{ { 0, 0, 1 }, { 0, 0, 1 }, { 0, 0, 1 } };
		const std::vector<nifly::Vector2> uvs(3);
		const std::vector<nifly::Triangle> triangles{ { 0, 1, 2 } };
		auto* shape = nif.CreateShapeFromData("Glove", &positions, &triangles, &uvs, &normals);
		nif.CreateSkinning(shape);
		std::vector<int> bones{ static_cast<int>(nif.GetBlockID(parent)), static_cast<int>(nif.GetBlockID(child)) };
		nif.SetShapeBoneIDList(shape, bones);
		nifly::MatTransform none, fromHand;
		fromHand.translation = { 0, 0, -10 };
		nif.SetShapeTransformSkinToBone(shape, 0, none);
		nif.SetShapeTransformSkinToBone(shape, 1, fromHand);
		// One vertex by each bone, and one halfway between them.
		const std::vector<std::pair<std::vector<std::uint8_t>, std::vector<float>>> weights{ { { 0 }, { 1.0f } }, { { 1 }, { 1.0f } }, { { 0, 1 }, { 0.5f, 0.5f } } };
		for (std::uint16_t vertex = 0; vertex < 3; ++vertex) {
			auto [ids, amounts] = weights[vertex];
			nif.SetShapeVertWeights("Glove", vertex, ids, amounts);
		}
		nifly::NiVector<nifly::BSDismemberSkinInstance::PartitionInfo> parts;
		nifly::BSDismemberSkinInstance::PartitionInfo hands;
		hands.partID = 33;
		parts.push_back(hands);
		nif.SetShapePartitions(shape, parts, { 0 });
		nif.UpdateSkinPartitions(shape);
		auto worn = std::make_unique<nifly::NiStringExtraData>();
		worn->name.get() = "Prn";
		worn->stringData.get() = "SHIELD";
		nif.AssignExtraData(nif.GetRootNode(), std::move(worn));
		auto graph = std::make_unique<nifly::BSBehaviorGraphExtraData>();
		graph->name.get() = "BGED";
		graph->behaviorGraphFile.get() = "AuxBones\\Tail\\TailProject.hkx";
		nif.AssignExtraData(nif.GetRootNode(), std::move(graph));
		const auto bytes = Saved(nif);

		std::string error;
		const auto stored = ReadModel(bytes, &error), posed = ReadModel(bytes, &error, Skins::Posed);
		assert(stored && stored->shapes.size() == 1 && stored->shapes[0].skinned && posed && posed->shapes.size() == 1);
		const auto at = [](const Vec3& a_point, float x, float y, float z) { return Near(a_point.x, x, 0.02f) && Near(a_point.y, y, 0.02f) && Near(a_point.z, z, 0.02f); };
		// Only asked for: LOD reads them as stored.
		assert(at(stored->shapes[0].positions[0], 0, 0, 0) && at(stored->shapes[0].positions[1], 1, 0, 0) && at(stored->shapes[0].positions[2], 0, 1, 0));
		assert(at(posed->shapes[0].positions[0], 0, 0, 50) && at(posed->shapes[0].positions[1], 21, 0, 40) && at(posed->shapes[0].positions[2], 10, 1, 45));
		assert(Near(posed->shapes[0].normals[2].z, 1.0f, 0.02f));
		assert(stored->nodes.empty() && posed->nodes.empty() && !stored->shapes[0].skin && !posed->shapes[0].skin);

		// Kept, the shape is as it's stored, and says what its bones do: the same as posing it by them.
		const auto kept = ReadModel(bytes, &error, Skins::Kept);
		assert(kept && kept->shapes.size() == 1 && kept->shapes[0].skin && kept->nodes.size() == 3 && kept->wornOn == "SHIELD" && kept->behavior == "AuxBones\\Tail\\TailProject.hkx" && posed->behavior.empty());
		const auto& nodes = kept->nodes;
		assert(nodes[0].parent == -1 && nodes[1].name == "Hip" && nodes[1].parent == 0 && nodes[2].name == "Hand" && nodes[2].parent == 1 && at(nodes[2].local.translation, 20, 0, 0));
		const auto& skin = *kept->shapes[0].skin;
		assert((skin.bones == std::vector{ 1, 2 }) && skin.toBone.size() == 2 && skin.weights.size() == 3 && (kept->shapes[0].bodyParts == std::vector<std::uint16_t>{ 33 }));
		assert(at(kept->shapes[0].positions[1], 1, 0, 0));
		const std::array toModel{ Transform{}, nodes[1].local, nodes[1].local * nodes[2].local };
		for (std::size_t v = 0; v < 3; ++v) {
			Vec3 point{};
			for (std::size_t i = 0; i < Skin::kInfluences; ++i) {
				const auto bone = skin.indices[v][i];
				point = point + toModel[static_cast<std::size_t>(skin.bones[bone])].Apply(skin.toBone[bone].Apply(kept->shapes[0].positions[v])) * skin.weights[v][i];
			}
			const auto& same = posed->shapes[0].positions[v];
			assert(at(point, same.x, same.y, same.z));
		}
	}

	// A head part's positions are the shape's own, and the rest of its vertices are the skin partition's: a damaged file can
	// have more of these than of those.
	void TestHeadPart()
	{
		nifly::NifFile nif;
		nif.Create(nifly::NiVersion::getSSE());
		const std::vector<nifly::Vector3> positions{ { 11, 5, 7 }, { 12, 5, 7 }, { 11, 6, 7 } };
		const std::vector<nifly::Vector2> uvs(3);
		const std::vector<nifly::Triangle> triangles{ { 0, 1, 2 } };
		auto& header = nif.GetHeader();
		auto head = std::make_unique<nifly::BSDynamicTriShape>();
		head->Create(header.GetVersion(), &positions, &triangles, &uvs);
		head->name.get() = "Hair";
		auto* shape = head.get();
		header.ReplaceBlock(nif.GetBlockID(nif.CreateShapeFromData("Hair", &positions, &triangles, &uvs)), std::move(head));
		nif.CreateSkinning(shape);
		auto bytes = Saved(nif);

		std::string error;
		const auto whole = ReadModel(bytes, &error);
		assert(whole && whole->shapes.size() == 1 && whole->shapes[0].positions.size() == 3);
		assert(Near(whole->shapes[0].positions[1].x, 12.0f) && Near(whole->shapes[0].positions[2].y, 6.0f));

		// The positions in the file: their size, then four numbers for each vertex. The shape's count is before that, and before
		// two numbers that are 0.
		const std::uint32_t size = 3 * 16;
		const std::array<float, 3> first{ 11, 5, 7 };
		std::vector<std::uint8_t> written(sizeof(size) + sizeof(first));
		std::memcpy(written.data(), &size, sizeof(size));
		std::memcpy(written.data() + sizeof(size), first.data(), sizeof(first));
		const auto found = std::ranges::search(bytes, written);
		assert(!found.empty());
		const auto at = static_cast<std::size_t>(found.begin() - bytes.begin());
		std::uint16_t count = 0;
		std::memcpy(&count, bytes.data() + at - 10, sizeof(count));
		assert(count == 3);
		// One fewer, and the file without it.
		const std::uint16_t fewer = 2;
		const std::uint32_t smaller = 2 * 16;
		std::memcpy(bytes.data() + at - 10, &fewer, sizeof(fewer));
		std::memcpy(bytes.data() + at, &smaller, sizeof(smaller));
		const auto last = bytes.begin() + static_cast<std::ptrdiff_t>(at + sizeof(size) + smaller);
		bytes.erase(last, last + 16);
		const auto damaged = ReadModel(bytes, &error);
		assert(damaged && damaged->shapes.empty() && damaged->skippedShapes == 1);
	}

	void TestEffect()
	{
		nifly::NifFile nif;
		nif.Create(nifly::NiVersion::getSSE());
		const std::vector<nifly::Vector3> positions{ { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 } };
		const std::vector<nifly::Vector2> uvs(3);
		const std::vector<nifly::Triangle> triangles{ { 0, 1, 2 } };
		auto* shape = nif.CreateShapeFromData("Flame", &positions, &triangles, &uvs);
		auto effect = std::make_unique<nifly::BSEffectShaderProperty>();
		effect->sourceTexture.get() = "textures\\flame.dds";
		effect->greyscaleTexture.get() = "textures\\gradient.dds";
		effect->baseColor = nifly::Color4(0.1f, 0.2f, 0.3f, 0.4f);
		effect->baseColorScale = 2.5f;
		effect->falloffStartAngle = 0.9f;
		effect->falloffStopAngle = 0.3f;
		effect->falloffStartOpacity = 1.0f;
		effect->falloffStopOpacity = 0.25f;
		auto& header = nif.GetHeader();
		header.ReplaceBlock(shape->ShaderPropertyRef()->index, std::move(effect));

		std::string error;
		const auto model = ReadModel(Saved(nif), &error);
		assert(model && model->shapes.size() == 1);
		const auto& shader = model->shapes[0].shader;
		assert(shader.kind == ShaderKind::Effect && shader.effectTexture == "textures\\flame.dds" && shader.effectPalette == "textures\\gradient.dds");
		assert(Near(shader.effectColor.x, 0.1f) && Near(shader.effectColor.w, 0.4f) && Near(shader.effectColorScale, 2.5f));
		assert(Near(shader.effectFalloff.x, 0.9f) && Near(shader.effectFalloff.y, 0.3f) && Near(shader.effectFalloff.z, 1.0f) && Near(shader.effectFalloff.w, 0.25f));
	}

	// What only the Creation Kit shows: a shape by its own name, and all below a node by the node's.
	void TestEditorParts()
	{
		nifly::NifFile nif;
		nif.Create(nifly::NiVersion::getSSE());
		const std::vector<nifly::Vector3> positions{ { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 } };
		const std::vector<nifly::Vector2> uvs(3);
		const std::vector<nifly::Triangle> triangles{ { 0, 1, 2 } };
		nif.CreateShapeFromData("Bench", &positions, &triangles, &uvs);
		nif.CreateShapeFromData("MarkerX:0", &positions, &triangles, &uvs);
		auto* node = nif.AddNode("EditorMarker", nifly::MatTransform());
		nif.SetParentNode(nif.CreateShapeFromData("Sitter", &positions, &triangles, &uvs), node);
		const auto bytes = Saved(nif);

		std::string error;
		const auto game = ReadModel(bytes, &error), editor = ReadModel(bytes, &error, Skins::Stored, EditorParts::Kept);
		assert(game && game->shapes.size() == 1 && game->shapes[0].name == "Bench" && !game->shapes[0].editorOnly);
		// What's below a node left out isn't counted.
		assert(game->skippedShapes == 1 && game->editorPartsLeft);
		assert(editor && editor->shapes.size() == 3 && editor->skippedShapes == 0 && !editor->editorPartsLeft);
		for (const auto& shape : editor->shapes) assert(shape.editorOnly == (shape.name != "Bench"));
	}

	// Havok shapes under a node that stands somewhere, as triangles in the game's units.
	void TestCollision()
	{
		constexpr float kHavok = 69.99125f;
		nifly::NifFile nif;
		nif.Create(nifly::NiVersion::getSSE());
		auto& header = nif.GetHeader();
		const auto body = [&](const char* a_name, nifly::Vector3 a_at, auto a_body, std::unique_ptr<nifly::bhkShape> a_shape, std::uint8_t a_layer) {
			nifly::MatTransform stands;
			stands.translation = a_at;
			auto* node = nif.AddNode(a_name, stands);
			a_body->shapeRef.index = header.AddBlock(std::move(a_shape));
			a_body->collisionFilter.layer = a_layer;
			auto object = std::make_unique<nifly::bhkCollisionObject>();
			object->bodyRef.index = header.AddBlock(std::move(a_body));
			node->collisionRef.index = header.AddBlock(std::move(object));
		};
		const auto bounds = [](const CollisionShape& a_shape) {
			Vec3 low = a_shape.positions.front(), high = low;
			for (const auto& p : a_shape.positions) {
				low = { std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z) };
				high = { std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z) };
			}
			return std::pair{ low, high };
		};

		// A box, moved by its body; the other kind of body says a place too, which doesn't count.
		auto box = std::make_unique<nifly::bhkBoxShape>();
		box->dimensions = { 1, 2, 3 };
		auto moved = std::make_unique<nifly::bhkRigidBodyT>();
		moved->translation = { 1, 0, 0, 0 };
		moved->rotation.z = moved->rotation.w = std::sqrt(0.5f);  // a quarter turn: its x is along y
		body("Box", { 100, 0, 0 }, std::move(moved), std::move(box), 1);
		auto ball = std::make_unique<nifly::bhkSphereShape>();
		ball->radius = 2;
		auto still = std::make_unique<nifly::bhkRigidBody>();
		still->translation = { 50, 0, 0, 0 };
		body("Ball", { 0, 0, 0 }, std::move(still), std::move(ball), 4);

		// A compressed mesh: one big triangle, and a chunk of one strip of two and one triangle by itself.
		auto data = std::make_unique<nifly::bhkCompressedMeshShapeData>();
		data->bigVerts.resize(3);
		data->bigVerts[1].x = 1;
		data->bigVerts[2].y = 1;
		data->bigTris.resize(1);
		data->bigTris[0].triangle2 = 1;
		data->bigTris[0].triangle3 = 2;
		data->transforms.resize(1);
		data->transforms[0].translation.z = 1;
		data->transforms[0].rotation.w = 1;
		data->chunks.resize(1);
		auto& chunk = data->chunks[0];
		chunk.translation.x = 2;
		const std::uint16_t verts[]{ 0, 0, 0, 1000, 0, 0, 0, 1000, 0, 1000, 1000, 0 }, indices[]{ 0, 1, 2, 3, 0, 1, 3 };
		chunk.verts.resize(12);
		for (std::uint32_t i = 0; i < 12; ++i) chunk.verts[i] = verts[i];
		chunk.indices.resize(7);
		for (std::uint32_t i = 0; i < 7; ++i) chunk.indices[i] = indices[i];
		chunk.strips.resize(1);
		chunk.strips[0] = 4;
		auto compressed = std::make_unique<nifly::bhkCompressedMeshShape>();
		compressed->dataRef.index = header.AddBlock(std::move(data));
		auto tree = std::make_unique<nifly::bhkMoppBvTreeShape>();
		tree->shapeRef.index = header.AddBlock(std::move(compressed));
		body("Mesh", { 0, 0, 0 }, std::make_unique<nifly::bhkRigidBody>(), std::move(tree), 1);
		body("Plane", { 0, 0, 0 }, std::make_unique<nifly::bhkRigidBody>(), std::make_unique<nifly::bhkPlaneShape>(), 1);

		std::string error;
		const auto read = ReadCollision(Saved(nif), &error);
		assert(read && error.empty());
		assert(read->shapes.size() == 3 && (read->left == std::map<std::string, std::uint32_t>{ { "bhkPlaneShape", 1 } }));
		const auto find = [&](const char* a_type) { return *std::ranges::find(read->shapes, a_type, &CollisionShape::type); };
		const auto boxed = find("bhkBoxShape");
		const auto [low, high] = bounds(boxed);
		assert(boxed.layer == 1 && boxed.indices.size() == 36);
		assert(Near(low.x, 100 + kHavok * (1 - 2), 0.05f) && Near(high.x, 100 + kHavok * 3, 0.05f) && Near(low.y, -kHavok, 0.05f) && Near(high.z, kHavok * 3, 0.05f));
		const auto round = find("bhkSphereShape");
		const auto [bottom, top] = bounds(round);
		assert(round.layer == 4 && Near(bottom.z, -2 * kHavok, 0.05f) && Near(top.z, 2 * kHavok, 0.05f) && Near(top.x, 2 * kHavok, 0.05f));
		const auto mesh = find("bhkCompressedMeshShape");
		const auto [least, most] = bounds(mesh);
		assert(mesh.indices.size() == 4 * 3 && Near(least.x, 0) && Near(most.x, 3 * kHavok, 0.05f) && Near(most.z, kHavok, 0.05f));
		assert(!ReadCollision(std::vector<std::uint8_t>{ 1, 2, 3 }));

		// A damaged file's list has itself twice: each time around would double what there is to read.
		nifly::NifFile damaged;
		damaged.Create(nifly::NiVersion::getSSE());
		auto endless = std::make_unique<nifly::bhkListShape>();
		auto* list = endless.get();
		const auto self = damaged.GetHeader().AddBlock(std::move(endless));
		for (int i = 0; i < 2; ++i) list->subShapeRefs.AddBlockRef(self);
		auto held = std::make_unique<nifly::bhkRigidBody>();
		held->shapeRef.index = self;
		auto object = std::make_unique<nifly::bhkCollisionObject>();
		object->bodyRef.index = damaged.GetHeader().AddBlock(std::move(held));
		damaged.AddNode("Endless", {})->collisionRef.index = damaged.GetHeader().AddBlock(std::move(object));
		// Not sorted: nifly would follow the list for ever.
		std::ostringstream output(std::ios::binary);
		assert(damaged.Save(output, { .optimize = false, .sortBlocks = false }) == 0);
		const auto text = output.str();
		const auto ended = ReadCollision(std::vector<std::uint8_t>(text.begin(), text.end()));
		assert(ended && ended->shapes.empty() && ended->left.contains("too many shapes"));
	}

	// A lid that opens about two axes, with a shape on it that's hidden until then, a glow that comes and goes, and a texture that
	// always runs over it.
	struct Moving
	{
		nifly::NifFile nif;
		nifly::NiNode* lid{ nullptr };
		nifly::NiShape* door{ nullptr };
		nifly::NiShape* ghost{ nullptr };
		nifly::NiControllerSequence* open{ nullptr };
		nifly::NiControllerManager* manager{ nullptr };
		nifly::NiTransformData* turned{ nullptr };
		nifly::BSEffectShaderPropertyFloatController* runs{ nullptr };

		template <class T>
		std::pair<T*, std::uint32_t> Add()
		{
			auto block = std::make_unique<T>();
			auto* raw = block.get();
			return { raw, nif.GetHeader().AddBlock(std::move(block)) };
		}

		template <class T>
		static void Keys(nifly::NiAnimationKeyGroup<T>& a_to, nifly::NiKeyType a_type, std::initializer_list<std::pair<float, T>> a_keys)
		{
			a_to.SetInterpolationType(a_type);
			for (const auto& [time, value] : a_keys) {
				nifly::NiAnimationKey<T> key;
				key.type = a_type;
				key.time = time;
				key.value = value;
				a_to.AddKey(key);
			}
		}

		std::uint32_t Number(std::initializer_list<std::pair<float, float>> a_keys)
		{
			const auto [data, dataId] = Add<nifly::NiFloatData>();
			Keys(data->data, nifly::LINEAR_KEY, a_keys);
			const auto [interpolator, id] = Add<nifly::NiFloatInterpolator>();
			interpolator->dataRef.index = dataId;
			return id;
		}

		void Link(const char* a_node, std::uint32_t a_interpolator, std::uint32_t a_controller, const char* a_type)
		{
			nifly::ControllerLink link;
			link.nodeName.get() = a_node;
			link.ctrlType.get() = a_type;
			link.interpolatorRef.index = a_interpolator;
			link.controllerRef.index = a_controller;
			open->controlledBlocks.push_back(link);
		}

		Moving()
		{
			nif.Create(nifly::NiVersion::getSSE());
			nifly::MatTransform hinge;
			hinge.translation = { 0, 0, 50 };
			lid = nif.AddNode("Lid", hinge);
			const std::vector<nifly::Vector3> positions{ { 0, 0, 0 }, { 10, 0, 0 }, { 0, 10, 0 } };
			const std::vector<nifly::Triangle> triangles{ { 0, 1, 2 } };
			const std::vector<nifly::Vector2> uvs{ { 0, 0 }, { 1, 0 }, { 0, 1 } };
			door = nif.CreateShapeFromData("Door", &positions, &triangles, &uvs);
			nif.SetParentNode(door, lid);
			ghost = nif.CreateShapeFromData("Ghost", &positions, &triangles, &uvs);
			nif.SetParentNode(ghost, lid);
			ghost->flags |= 1u;
			const auto [effect, effectId] = Add<nifly::BSEffectShaderProperty>();
			door->ShaderPropertyRef()->index = effectId;

			const auto [many, manyId] = Add<nifly::NiMultiTargetTransformController>();
			many->targetRef.index = nif.GetBlockID(nif.GetRootNode());
			const auto [sees, seesId] = Add<nifly::NiVisController>();
			sees->targetRef.index = nif.GetBlockID(ghost);
			sees->managerControlled = true;
			const auto [glows, glowsId] = Add<nifly::BSEffectShaderPropertyFloatController>();
			glows->targetRef.index = effectId;
			glows->managerControlled = true;
			glows->typeOfControlledVariable = 5;
			const auto [running, runsId] = Add<nifly::BSEffectShaderPropertyFloatController>();
			runs = running;
			runs->targetRef.index = effectId;
			runs->typeOfControlledVariable = 6;
			runs->flags = 1u << 3;
			runs->startTime = 0;
			runs->stopTime = 4;
			runs->interpolatorRef.index = Number({ { 0.0f, 0.0f }, { 4.0f, 1.0f } });
			effect->controllerRef.index = runsId;

			const auto [turns, turnsId] = Add<nifly::NiTransformData>();
			turned = turns;
			turned->rotationType = nifly::XYZ_ROTATION_KEY;
			constexpr auto kQuarter = 1.5707963f;
			Keys(turned->xRotations, nifly::LINEAR_KEY, { { 0.0f, 0.0f }, { 2.0f, kQuarter } });
			Keys(turned->zRotations, nifly::LINEAR_KEY, { { 0.0f, 0.0f }, { 2.0f, kQuarter } });
			const auto [moves, movesId] = Add<nifly::NiTransformInterpolator>();
			moves->dataRef.index = turnsId;
			// Those that aren't said.
			moves->translation = { -3.4028235e38f, -3.4028235e38f, -3.4028235e38f };
			moves->scale = -3.4028235e38f;
			const auto [shown, shownId] = Add<nifly::NiBoolData>();
			Keys<std::uint8_t>(shown->data, nifly::LINEAR_KEY, { { 0.0f, std::uint8_t{ 0 } }, { 1.0f, std::uint8_t{ 1 } } });
			const auto [truth, truthId] = Add<nifly::NiBoolInterpolator>();
			truth->dataRef.index = shownId;

			const auto [sequence, sequenceId] = Add<nifly::NiControllerSequence>();
			open = sequence;
			open->name.get() = "Open";
			open->cycleType = nifly::CYCLE_CLAMP;
			open->frequency = 1;
			open->stopTime = 2;
			Link("Lid", movesId, manyId, "NiTransformController");
			Link("Ghost", truthId, seesId, "NiVisController");
			Link("Door", Number({ { 0.0f, 0.0f }, { 2.0f, 1.0f } }), glowsId, "BSEffectShaderPropertyFloatController");
			Link("Nobody", movesId, manyId, "NiTransformController");
			const auto [managing, managerId] = Add<nifly::NiControllerManager>();
			manager = managing;
			manager->targetRef.index = nif.GetBlockID(nif.GetRootNode());
			manager->controllerSequenceRefs.AddBlockRef(sequenceId);
			nif.GetRootNode()->controllerRef.index = managerId;
		}

		// What's read of it.
		Model Read(Skins a_skins = Skins::Moving)
		{
			std::string error;
			auto model = ReadModel(Saved(nif), &error, a_skins);
			assert(model);
			return std::move(*model);
		}
	};

	void TestMoving()
	{
		Moving from;
		const auto model = from.Read();
		// Nobody else sees any of it: the hidden shape isn't there, and shapes are where the model has them.
		for (const auto skins : { Skins::Stored, Skins::Posed, Skins::Kept }) {
			const auto still = from.Read(skins);
			assert(still.shapes.size() == 1 && still.skippedShapes == 1 && still.sequences.empty() && Near(still.shapes[0].positions[0].z, 50) && still.shapes[0].node == -1);
			assert(still.controlled == (skins != Skins::Stored));
		}
		assert(model.controlled && model.shapes.size() == 2 && model.nodes.size() == 4 && model.sequences.size() == 2);
		const auto lid = static_cast<std::size_t>(std::ranges::find(model.nodes, "Lid", &Node::name) - model.nodes.begin()), ghost = static_cast<std::size_t>(std::ranges::find(model.nodes, "Ghost", &Node::name) - model.nodes.begin());
		const auto& door = model.shapes[0];
		assert(door.name == "Door" && model.nodes[static_cast<std::size_t>(door.node)].name == "Door" && model.nodes[static_cast<std::size_t>(door.node)].parent == static_cast<int>(lid) && door.positions[0].z == 0);
		const auto &open = model.sequences[0], &always = model.sequences[1];
		assert(open.name == "Open" && open.seconds == 2 && !open.loops && (open.left == std::map<std::string, std::uint32_t>{ { "NiMultiTargetTransformController", 1 } }));
		assert(always.name.empty() && always.seconds == 4 && always.loops && always.motions.size() == 1);

		const Played shut[]{ { &open, 0 } }, half[]{ { &open, 1 } }, whole[]{ { &open, 2 } };
		assert(NodesAt(model.nodes, {})[ghost].scale == 0 && NodesAt(model.nodes, shut)[ghost].scale == 0 && NodesAt(model.nodes, half)[ghost].scale == 1);
		// A quarter about X, then one about Z: what pointed along Y points up, and what pointed along X points along Y.
		const auto opened = NodesAt(model.nodes, whole)[lid];
		const auto up = opened.RotateVector({ 0, 1, 0 }), along = opened.RotateVector({ 1, 0, 0 });
		assert(Near(up.z, 1) && Near(along.y, 1) && Near(opened.translation.z, 50) && opened.scale == 1);
		const auto look = [&](std::span<const Played> a_played) {
			std::map<int, Shader> shaders{ { door.node, door.shader } };
			LooksAt(a_played, shaders);
			return shaders.at(door.node);
		};
		assert(Near(look(half).effectColor.w, 0.5f) && look(half).uvOffset.x == door.shader.uvOffset.x);
		const Played both[]{ { &always, 5 }, { &open, 1 } };
		assert(Near(look(both).uvOffset.x, 0.25f) && Near(look(both).effectColor.w, 0.5f));

		// By points of a spline, packed: from one place to another.
		{
			Moving splined;
			const auto [data, dataId] = splined.Add<nifly::NiBSplineData>();
			for (short point : { 0, 0, 0, 0, 0, 0, 32767, 0, 0, 32767, 0, 0 }) data->shortControlPoints.push_back(point);
			const auto [basis, basisId] = splined.Add<nifly::NiBSplineBasisData>();
			basis->numControlPoints = 4;
			const auto [moves, movesId] = splined.Add<nifly::NiBSplineCompTransformInterpolator>();
			moves->startTime = 0;
			moves->stopTime = 2;
			moves->splineDataRef.index = dataId;
			moves->basisDataRef.index = basisId;
			moves->rotationOffset = moves->scaleOffset = 0xFFFF;
			moves->translationBias = 10;
			moves->translationMultiplier = 8;
			splined.open->controlledBlocks[0].interpolatorRef.index = movesId;
			const auto moved = splined.Read();
			const Played middle[]{ { &moved.sequences[0], 1 } };
			const auto place = NodesAt(moved.nodes, middle)[lid].translation;
			assert(Near(place.x, 14) && Near(place.y, 10));
			// Points that aren't there move nothing.
			basis->numControlPoints = 5;
			const auto lost = splined.Read();
			const Played same[]{ { &lost.sequences[0], 1 } };
			assert(Near(NodesAt(lost.nodes, same)[lid].translation.x, 0));
		}
		// Numbers that are none, a controller after itself, a sequence listed twice and times out of order.
		{
			Moving damaged;
			damaged.runs->nextControllerRef.index = damaged.nif.GetBlockID(damaged.runs);
			damaged.manager->controllerSequenceRefs.AddBlockRef(damaged.nif.GetBlockID(damaged.open));
			auto wrong = damaged.turned->xRotations.GetKey(0);
			wrong.time = std::numeric_limits<float>::quiet_NaN();
			damaged.turned->xRotations.AddKey(wrong);
			wrong.time = 1;
			wrong.value = std::numeric_limits<float>::infinity();
			damaged.turned->xRotations.AddKey(wrong);
			wrong.value = 0;
			damaged.turned->xRotations.AddKey(wrong);
			const auto read = damaged.Read();
			assert(read.sequences.size() == 2);
			for (const double time : { 0.0, 0.5, 1.5, 2.0 }) {
				const Played played[]{ { &read.sequences[0], time } };
				for (const auto& row : NodesAt(read.nodes, played)[lid].rotation) for (const auto value : row) assert(std::isfinite(value));
			}
			damaged.open->stopTime = std::numeric_limits<float>::quiet_NaN();
			assert(damaged.Read().sequences.size() == 1);
		}
		// Each of many shapes with one look that many controllers change: what's kept stays within bounds.
		{
			Moving crowd;
			const std::vector<nifly::Vector3> positions{ { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 } };
			const std::vector<nifly::Triangle> triangles{ { 0, 1, 2 } };
			const std::vector<nifly::Vector2> uvs(3);
			for (int i = 0; i < 400; ++i) crowd.nif.CreateShapeFromData("Door" + std::to_string(i), &positions, &triangles, &uvs)->ShaderPropertyRef()->index = crowd.door->ShaderPropertyRef()->index;
			const auto link = crowd.open->controlledBlocks[2];
			for (int i = 0; i < 400; ++i) {
				auto again = link;
				crowd.open->controlledBlocks.push_back(again);
			}
			std::size_t motions = 0;
			for (const auto& sequence : crowd.Read().sequences) motions += sequence.motions.size();
			assert(motions == 100000);
		}
		// Many managers with the same long list of names: it's read once, not for each.
		{
			Moving crowd;
			constexpr std::uint32_t kManagers = 2000, kNames = 200000;
			const auto [palette, paletteId] = crowd.Add<nifly::NiDefaultAVObjectPalette>();
			for (std::uint32_t i = 0; i < kNames; ++i) {
				nifly::AVObject entry;
				entry.name.get() = "Lid";
				entry.objectRef.index = crowd.nif.GetBlockID(crowd.lid);
				palette->objects.push_back(entry);
			}
			crowd.manager->objectPaletteRef.index = paletteId;
			auto* last = crowd.manager;
			for (std::uint32_t i = 0; i < kManagers; ++i) {
				const auto [next, id] = crowd.Add<nifly::NiControllerManager>();
				next->objectPaletteRef.index = paletteId;
				last->nextControllerRef.index = id;
				last = next;
			}
			const auto bytes = Saved(crowd.nif);
			const auto began = std::chrono::steady_clock::now();
			std::string error;
			const auto read = ReadModel(bytes, &error, Skins::Moving);
			assert(read && read->sequences.size() == 2 && std::chrono::steady_clock::now() - began < std::chrono::seconds(1));
		}
	}
}

int main()
{
	TestEditorParts();
	TestCollision();
	TestCurves();
	TestMoving();
	TestPosing();
	TestHeadPart();
	TestEffect();

	// A block like an object LOD BTO: a node placed at the quad, a multibound node holding a segmented shape.
	OutNode root{ .type = NodeType::NiNode, .name = "obj" };
	OutNode bound{ .type = NodeType::BSMultiBoundNode, .name = "", .multiBound = AxisAlignedBox{ { 50, 50, 10 }, { 50, 50, 10 } }, .cullingMode = 1 };
	auto shape = Quad("objSnow", 10.0f);
	shape.subIndex = true;
	shape.segments = { { 0, 1 }, { 3, 1 } };
	shape.transform.translation = { 4096.0f * 3, 4096.0f * 2, 0.0f };
	shape.transform.scale = 4.0f;
	shape.largeReference = true;
	shape.shader.alphaTest = true;
	bound.shapes.push_back(std::move(shape));
	root.children.push_back(std::move(bound));

	OutNode plain{ .type = NodeType::BSFadeNode, .name = "water" };
	auto water = Quad("water", 0.0f);
	water.shader.kind = ShaderKind::None;
	water.colors.clear();
	plain.shapes.push_back(std::move(water));
	root.children.push_back(std::move(plain));

	std::vector<std::uint8_t> bytes;
	std::string error;
	assert(WriteNif(root, bytes, &error));
	assert(error.empty() && bytes.size() > 100);

	const auto model = ReadModel(bytes, &error);
	assert(model && model->shapes.size() == 2);
	const auto& objSnow = model->shapes[0];
	assert(objSnow.name == "objSnow");
	assert(objSnow.blockType == "BSSubIndexTriShape");
	assert(objSnow.indices.size() == 6);
	// The shape's transform is applied when read: scale 4 then the quad offset.
	assert(Near(objSnow.positions[1].x, 12288.0f + 400.0f) && Near(objSnow.positions[1].z, 40.0f));
	assert(objSnow.uvs.size() == 4 && Near(objSnow.uvs[1].x, 1.0f));
	assert(objSnow.colors.size() == 4 && Near(objSnow.colors[3].w, 0.5f, 0.01f));
	assert(objSnow.normals.size() == 4 && Near(objSnow.normals[0].z, 1.0f, 0.01f));
	assert(objSnow.shader.kind == ShaderKind::Lighting);
	assert(objSnow.shader.flags1 == 0x80000300u && objSnow.shader.flags2 == 0x25u);
	assert(objSnow.shader.textures[0] == "textures\\lod\\rock.dds");
	assert(objSnow.shader.alphaTest && objSnow.shader.alphaThreshold == 128);
	assert(Near(objSnow.shader.specularColor.x, 1.0f) && Near(objSnow.shader.specularStrength, 1.0f));
	assert(Near(objSnow.shader.parallaxInnerLayerTextureScale.x, 1.0f) && Near(objSnow.shader.parallaxRefractionScale, 1.0f));
	assert(model->shapes[1].shader.kind == ShaderKind::None);
	assert(model->shapes[1].colors.empty());

	const auto structure = InspectStructure(bytes, &error);
	assert(structure && structure->hasRoot && structure->fileVersion == 0x14020007u);
	assert(structure->userVersion == 12 && structure->streamVersion == 100);
	bool textureFound = false;
	for (std::size_t i = 0; i < structure->blocks.size(); ++i) {
		const auto& block = structure->blocks[i];
		assert(block.id == i && !block.opaque && !block.controller);
		for (const auto child : block.children) assert(child < structure->blocks.size());
		for (const auto& texture : block.textures) if (texture == "textures\\lod\\rock.dds") textureFound = true;
	}
	assert(textureFound);
	const auto textureBlock = std::ranges::find_if(structure->blocks, [](const auto& block) {
		return block.type == "BSShaderTextureSet" && std::ranges::find(block.textures, "textures\\lod\\rock.dds") != block.textures.end();
	});
	assert(textureBlock != structure->blocks.end());
	assert(textureBlock->textureSlots.size() == 9 && textureBlock->textureSlots[0] == "textures\\lod\\rock.dds");
	assert(textureBlock->textureSlots[8].empty());
	const auto rawShape = std::ranges::find_if(structure->blocks, [](const auto& block) { return block.shape && block.name == "objSnow"; });
	assert(rawShape != structure->blocks.end() && rawShape->sceneObject && rawShape->shaderRef);
	const auto& rawShader = structure->blocks[*rawShape->shaderRef];
	assert(rawShader.shaderProperty && rawShader.textureSetRef == textureBlock->id);
	const auto& rawRoot = structure->blocks[structure->roots[0]];
	assert(rawRoot.sceneChildren.size() == 2 && structure->blocks[rawRoot.sceneChildren[0]].type == "BSMultiBoundNode");
	const std::array<TextureSetEdit, 1> edits{ TextureSetEdit{textureBlock->id, 0, "textures\\lod\\rock.dds", "textures\\prepared\\changed.dds"} };
	const auto prepared = RewriteTextureSets(bytes, edits, &error);
	assert(prepared);
	const auto preparedModel = ReadModel(*prepared, &error);
	assert(preparedModel && preparedModel->shapes.size() == model->shapes.size());
	assert(preparedModel->shapes[0].shader.textures[0] == "textures\\prepared\\changed.dds");
	assert(Near(preparedModel->shapes[0].positions[1].x, objSnow.positions[1].x));
	assert(preparedModel->shapes[0].shader.alphaFlags == objSnow.shader.alphaFlags);
	assert(RewriteTextureSets(bytes, {}, &error) == bytes);
	auto stale = edits; stale[0].expected = "textures\\stale.dds";
	assert(!RewriteTextureSets(bytes, stale, &error));
	auto brokenFooter = bytes;
	for (std::size_t i = brokenFooter.size() - 8; i < brokenFooter.size() - 4; ++i) brokenFooter[i] = 0xff;
	assert(!RewriteTextureSets(brokenFooter, edits, &error));
	// Raw inspection must retain paths the ordinary nifly load would trim before a caller can validate them.
	const std::string unsafeTexture = "C:\\mods\\Data\\textures\\outside.dds";
	root.children[0].shapes[0].shader.textures[0] = unsafeTexture;
	std::vector<std::uint8_t> unsafeBytes;
	assert(WriteNif(root, unsafeBytes, &error));
	const auto raw = InspectStructure(unsafeBytes, &error);
	assert(raw);
	bool unsafeFound = false;
	for (const auto& block : raw->blocks)
		for (const auto& texture : block.textures) if (texture == unsafeTexture) unsafeFound = true;
	assert(unsafeFound);
	assert(!InspectStructure(std::vector<std::uint8_t>(64, 0x41), &error));
	assert(!ReadModel(std::vector<std::uint8_t>(64, 0x41), &error));
	// Independent write/reopen coverage for common and conditional SE lighting parameters.
	for (const std::uint32_t type : {0u, 1u, 5u, 6u, 7u, 11u, 14u, 16u}) {
		OutNode materialRoot; auto material = Quad("material", 0); auto& input = material.shader;
		input.shaderType = type; input.refractionStrength = 0.15f; input.glossiness = 0.04f;
		input.specularColor = {0.2f, 0.3f, 0.4f}; input.specularStrength = 0.7f; input.softLighting = 0.25f; input.rimLightPower = 0.75f;
		input.environmentMapScale = 0.6f; input.skinTintColor = {0.3f, 0.4f, 0.5f}; input.hairTintColor = {0.4f, 0.5f, 0.6f};
		input.lightingMaxPasses = 3; input.lightingScale = 0.8f;
		input.parallaxInnerLayerThickness = 0.2f; input.parallaxRefractionScale = 0.3f;
		input.parallaxInnerLayerTextureScale = {1.2f, 1.3f}; input.parallaxEnvironmentMapStrength = 0.4f;
		input.sparkleParameters = {0.1f, 0.2f, 0.3f, 0.4f}; input.eyeCubemapScale = 0.5f;
		input.eyeLeftReflectionCenter = {1, 2, 3}; input.eyeRightReflectionCenter = {-1, -2, -3};
		materialRoot.shapes.push_back(material);
		std::vector<std::uint8_t> written; assert(WriteNif(materialRoot, written, &error));
		const auto reopened = ReadModel(written, &error); assert(reopened && reopened->shapes.size() == 1);
		const auto& output = reopened->shapes[0].shader;
		assert(output.shaderType == type && Near(output.refractionStrength, 0.15f) && Near(output.glossiness, 0.04f));
		assert(Near(output.specularColor.x, 0.2f) && Near(output.specularColor.y, 0.3f) && Near(output.specularColor.z, 0.4f));
		assert(Near(output.specularStrength, 0.7f) && Near(output.softLighting, 0.25f) && Near(output.rimLightPower, 0.75f));
		if (type == 1) assert(Near(output.environmentMapScale, 0.6f));
		if (type == 5) assert(Near(output.skinTintColor.x, 0.3f));
		if (type == 6) assert(Near(output.hairTintColor.z, 0.6f));
		if (type == 7) assert(Near(output.lightingMaxPasses, 3) && Near(output.lightingScale, 0.8f));
		if (type == 11) assert(Near(output.parallaxInnerLayerThickness, 0.2f) && Near(output.parallaxRefractionScale, 0.3f)
			&& Near(output.parallaxInnerLayerTextureScale.x, 1.2f) && Near(output.parallaxInnerLayerTextureScale.y, 1.3f) && Near(output.parallaxEnvironmentMapStrength, 0.4f));
		if (type == 14) assert(Near(output.sparkleParameters.w, 0.4f));
		if (type == 16) assert(Near(output.eyeCubemapScale, 0.5f) && Near(output.eyeLeftReflectionCenter.x, 1) && Near(output.eyeRightReflectionCenter.z, -3));
	}

	std::cout << "tesworld nif tests passed\n";
	return 0;
}