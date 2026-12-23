#include "tesworld/NifMotion.h"
#include "NifMotionReader.h"
#include "tesworld/Nif.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <set>
#include <string_view>
#include <unordered_map>

#include <Animation.hpp>
#include <NifFile.hpp>
#include <Objects.hpp>
#include <Shaders.hpp>

namespace tesworld::nif
{
	namespace
	{
		using Four = std::array<float, 4>;

		bool AllFinite(const Four& a_value) { return std::ranges::all_of(a_value, [](float v) { return std::isfinite(v); }); }

		// No key has a number like this one: it stands for none.
		bool IsSaid(float a_value) { return std::isfinite(a_value) && std::abs(a_value) < 1e37f; }

		float Dot4(const Four& a, const Four& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]; }

		Four Unit(const Four& a_value)
		{
			const auto length = std::sqrt(Dot4(a_value, a_value));
			if (!(length > 1e-12f) || !std::isfinite(length)) return { 1.0f, 0.0f, 0.0f, 0.0f };
			return { a_value[0] / length, a_value[1] / length, a_value[2] / length, a_value[3] / length };
		}

		// From one direction to another the short way round, evenly.
		Four Slerp(const Four& a_from, const Four& a_to, float a_part)
		{
			auto cosine = Dot4(a_from, a_to);
			const auto sign = cosine < 0.0f ? -1.0f : 1.0f;
			cosine = std::min(std::abs(cosine), 1.0f);
			auto from = 1.0f - a_part, to = a_part;
			if (cosine < 0.9999f) {
				const auto angle = std::acos(cosine);
				from = std::sin(from * angle) / std::sin(angle);
				to = std::sin(to * angle) / std::sin(angle);
			}
			to *= sign;
			Four result;
			for (std::size_t i = 0; i < 4; ++i) result[i] = a_from[i] * from + a_to[i] * to;
			return Unit(result);
		}

		using Rotation = decltype(Transform::rotation);

		Rotation RotationOf(const Four& a_quaternion)
		{
			const auto [w, x, y, z] = Unit(a_quaternion);
			return { {
				{ 1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y) },
				{ 2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x) },
				{ 2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y) },
			} };
		}

		// About X first, then Y, then Z.
		Rotation RotationOf(const std::array<float, 3>& a_angles)
		{
			const auto sx = std::sin(a_angles[0]), sy = std::sin(a_angles[1]), sz = std::sin(a_angles[2]);
			const auto cx = std::cos(a_angles[0]), cy = std::cos(a_angles[1]), cz = std::cos(a_angles[2]);
			return { {
				{ cz * cy, cz * sy * sx - sz * cx, cz * sy * cx + sz * sx },
				{ sz * cy, sz * sy * sx + cz * cx, sz * sy * cx - cz * sx },
				{ -sy, cy * sx, cy * cx },
			} };
		}
	}

	std::array<float, 4> Curve::At(float a_time) const
	{
		if (keys.empty()) return {};
		if (kind == Kind::Spline) {
			// Open at both ends: the first and last points are on it.
			const auto count = keys.size();
			if (count < 4) return keys.front().value;
			const auto last = static_cast<float>(count - 3);
			const auto length = stop - start;
			const auto at = length > 0.0f ? std::clamp((a_time - start) / length, 0.0f, 1.0f) * last : 0.0f;
			const auto span = std::min(static_cast<std::size_t>(at), count - 4);
			const auto knot = [&](std::size_t a_index) { return std::clamp(static_cast<float>(a_index) - 3.0f, 0.0f, last); };
			std::array<Four, 4> points;
			for (std::size_t i = 0; i < 4; ++i) points[i] = keys[span + i].value;
			for (std::size_t round = 1; round < 4; ++round) {
				for (std::size_t i = 3; i >= round; --i) {
					const auto low = knot(span + i), high = knot(span + i + 4 - round);
					const auto part = high > low ? (at - low) / (high - low) : 0.0f;
					for (std::size_t c = 0; c < 4; ++c) points[i][c] = points[i - 1][c] * (1.0f - part) + points[i][c] * part;
				}
			}
			return turns ? Unit(points[3]) : points[3];
		}
		const auto after = std::ranges::upper_bound(keys, a_time, {}, &Key::time);
		if (after == keys.begin()) return keys.front().value;
		const auto& from = *(after - 1);
		if (after == keys.end() || kind == Kind::Step) return from.value;
		const auto& to = *after;
		const auto part = (a_time - from.time) / (to.time - from.time);
		if (turns) return Slerp(from.value, to.value, part);
		Four result;
		const auto square = part * part, cube = square * part;
		for (std::size_t i = 0; i < 4; ++i) {
			result[i] = kind == Kind::Linear ? from.value[i] + (to.value[i] - from.value[i]) * part :
											   from.value[i] * (2 * cube - 3 * square + 1) + to.value[i] * (3 * square - 2 * cube) + from.out[i] * (cube - 2 * square + part) + to.in[i] * (cube - square);
		}
		return result;
	}

	float Timing::At(double a_seconds) const
	{
		const auto length = static_cast<double>(stop) - start;
		if (!(length > 0.0)) return start;
		auto at = a_seconds * frequency + phase;
		if (at < start || at > stop) {
			const auto rounds = (at - start) / length, whole = std::floor(rounds);
			switch (cycle) {
			case Cycle::Loop: at = start + (rounds - whole) * length; break;
			case Cycle::Reverse: at = std::fmod(whole, 2.0) == 0.0 ? start + (rounds - whole) * length : stop - (rounds - whole) * length; break;
			case Cycle::Clamp: at = std::clamp(at, static_cast<double>(start), static_cast<double>(stop)); break;
			}
		}
		return static_cast<float>(backwards ? start + (stop - at) : at);
	}

	double Timing::Seconds() const
	{
		const auto length = (static_cast<double>(stop) - start) / frequency * (cycle == Cycle::Reverse ? 2.0 : 1.0);
		return std::isfinite(length) && length > 0.0 ? length : 0.0;
	}

	std::vector<Transform> NodesAt(std::span<const Node> a_nodes, std::span<const Played> a_played)
	{
		std::vector<Transform> places;
		std::vector<bool> seen;
		for (const auto& node : a_nodes) {
			places.push_back(node.local);
			seen.push_back(!node.hidden);
		}
		std::unordered_map<int, std::array<float, 3>> turned;
		for (const auto& [sequence, seconds] : a_played) {
			for (const auto& [what, number, curve, timing] : sequence->motions) {
				if (what > Moves::Seen) continue;
				const auto value = curve->At(timing.At(seconds));
				if (!AllFinite(value)) continue;
				const auto index = static_cast<std::size_t>(number);
				auto& place = places.at(index);
				switch (what) {
				case Moves::Place: place.translation = { value[0], value[1], value[2] }; break;
				case Moves::Size: place.scale = value[0]; break;
				case Moves::Seen: seen[index] = value[0] >= 0.5f; break;
				case Moves::Turn:
					place.rotation = RotationOf(value);
					turned.erase(number);
					break;
				default: turned[number].at(static_cast<std::size_t>(what) - static_cast<std::size_t>(Moves::TurnX)) = value[0]; break;
				}
			}
		}
		for (const auto& [number, angles] : turned) places[static_cast<std::size_t>(number)].rotation = RotationOf(angles);
		for (std::size_t i = 0; i < places.size(); ++i) if (!seen[i]) places[i].scale = 0.0f;
		return places;
	}

	void LooksAt(std::span<const Played> a_played, std::map<int, Shader>& a_shaders)
	{
		for (const auto& [sequence, seconds] : a_played) {
			for (const auto& [what, node, curve, timing] : sequence->motions) {
				if (what <= Moves::Seen) continue;
				const auto found = a_shaders.find(node);
				if (found == a_shaders.end()) continue;
				const auto value = curve->At(timing.At(seconds));
				if (!AllFinite(value)) continue;
				auto& shader = found->second;
				const auto effect = shader.kind == ShaderKind::Effect;
				const Vec3 color{ value[0], value[1], value[2] };
				switch (what) {
				case Moves::Color:
					if (effect) shader.effectColor = { color.x, color.y, color.z, shader.effectColor.w };
					else shader.emissiveColor = color;
					break;
				case Moves::ColorScale: (effect ? shader.effectColorScale : shader.emissiveMultiple) = value[0]; break;
				case Moves::SpecularColor: shader.specularColor = color; break;
				case Moves::SpecularStrength: shader.specularStrength = value[0]; break;
				case Moves::Glossiness: shader.glossiness = value[0]; break;
				case Moves::EnvironmentScale: shader.environmentMapScale = value[0]; break;
				case Moves::Refraction: shader.refractionStrength = value[0]; break;
				case Moves::Opacity: (effect ? shader.effectColor.w : shader.alpha) = value[0]; break;
				case Moves::Threshold: shader.alphaThreshold = static_cast<std::uint8_t>(std::clamp(value[0], 0.0f, 255.0f)); break;
				case Moves::OffsetU: shader.uvOffset.x = value[0]; break;
				case Moves::OffsetV: shader.uvOffset.y = value[0]; break;
				case Moves::ScaleU: shader.uvScale.x = value[0]; break;
				case Moves::ScaleV: shader.uvScale.y = value[0]; break;
				case Moves::FalloffStart: shader.effectFalloff.x = value[0]; break;
				case Moves::FalloffStop: shader.effectFalloff.y = value[0]; break;
				case Moves::FalloffStartOpacity: shader.effectFalloff.z = value[0]; break;
				case Moves::FalloffStopOpacity: shader.effectFalloff.w = value[0]; break;
				default: break;
				}
			}
		}
	}

	namespace
	{
		Four FourOf(float a_value) { return { a_value }; }
		Four FourOf(std::uint8_t a_value) { return { static_cast<float>(a_value) }; }
		Four FourOf(const nifly::Vector3& a_value) { return { a_value.x, a_value.y, a_value.z }; }
		Four FourOf(const nifly::Quaternion& a_value) { return { a_value.w, a_value.x, a_value.y, a_value.z }; }

		using CurvePtr = std::shared_ptr<const Curve>;

		// Tangents for keys that say how tight and how leaning the curve is there in their place.
		void Tighten(Curve& a_curve, const std::vector<nifly::TBC>& a_said)
		{
			auto& keys = a_curve.keys;
			for (std::size_t k = 0; k < keys.size(); ++k) {
				const auto first = k == 0, last = k + 1 == keys.size();
				const auto before = first ? 0.0f : keys[k].time - keys[k - 1].time, after = last ? 0.0f : keys[k + 1].time - keys[k].time;
				const auto [tension, bias, continuity] = a_said[k];
				for (std::size_t i = 0; i < 4; ++i) {
					auto come = first ? 0.0f : keys[k].value[i] - keys[k - 1].value[i], go = last ? come : keys[k + 1].value[i] - keys[k].value[i];
					if (first) come = go;
					const auto mix = [&](float a_continuity) {
						return (1 - tension) * ((1 + bias) * (1 + a_continuity) * come + (1 - bias) * (1 - a_continuity) * go) * 0.5f;
					};
					// Keys further apart on one side have the steeper way there.
					const auto both = before + after;
					keys[k].in[i] = mix(-continuity) * (first || last || !(both > 0.0f) ? 1.0f : 2.0f * before / both);
					keys[k].out[i] = mix(continuity) * (first || last || !(both > 0.0f) ? 1.0f : 2.0f * after / both);
				}
			}
		}

		// a_key: gives a key's number as nifly has it. Null for one without a key that says anything.
		template <class Get>
		CurvePtr CurveOf(std::size_t a_count, nifly::NiKeyType a_type, const Get& a_key, bool a_turns = false)
		{
			auto curve = std::make_shared<Curve>();
			curve->turns = a_turns;
			curve->kind = a_type == nifly::CONST_KEY ? Curve::Kind::Step : !a_turns && (a_type == nifly::QUADRATIC_KEY || a_type == nifly::TBC_KEY) ? Curve::Kind::Smooth : Curve::Kind::Linear;
			std::vector<std::pair<Curve::Key, nifly::TBC>> keys;
			for (std::size_t i = 0; i < a_count; ++i) {
				const auto from = a_key(i);
				Curve::Key key{ .time = from.time, .value = FourOf(from.value) };
				if (a_type == nifly::QUADRATIC_KEY && !a_turns) {
					key.in = FourOf(from.forward);
					key.out = FourOf(from.backward);
				}
				if (a_turns) key.value = Unit(key.value);
				if (std::isfinite(key.time) && AllFinite(key.value) && AllFinite(key.in) && AllFinite(key.out)) keys.emplace_back(key, from.tbc);
			}
			if (keys.empty()) return nullptr;
			std::ranges::stable_sort(keys, {}, [](const auto& a_pair) { return a_pair.first.time; });
			std::vector<nifly::TBC> said;
			for (const auto& [key, tbc] : keys) {
				curve->keys.push_back(key);
				said.push_back(tbc);
			}
			if (a_type == nifly::TBC_KEY && curve->kind == Curve::Kind::Smooth) Tighten(*curve, said);
			return curve;
		}

		template <class T>
		CurvePtr CurveOf(const nifly::NiAnimationKeyGroup<T>& a_keys)
		{
			return CurveOf(a_keys.GetNumKeys(), a_keys.GetInterpolationType(), [&](std::size_t i) { return a_keys.GetKey(static_cast<int>(i)); });
		}

		CurvePtr Constant(const Four& a_value, bool a_turns = false)
		{
			if (!std::ranges::all_of(a_value, IsSaid)) return nullptr;
			auto curve = std::make_shared<Curve>();
			curve->turns = a_turns;
			curve->keys.push_back({ .value = a_turns ? Unit(a_value) : a_value });
			return curve;
		}

		// What an interpolator says: of a node's place, or of one thing.
		struct Said
		{
			std::vector<std::pair<Moves, CurvePtr>> place;
			CurvePtr value;
		};

		class Reader
		{
		public:
			Reader(nifly::NifFile& a_nif, const std::map<const nifly::NiObject*, int>& a_nodes) : _nif(a_nif), _nodes(a_nodes)
			{
				std::vector<std::pair<int, const nifly::NiObject*>> ordered;
				for (const auto& [object, number] : a_nodes) ordered.emplace_back(number, object);
				std::ranges::sort(ordered);
				for (const auto& [number, object] : ordered) {
					const auto* named = dynamic_cast<const nifly::NiAVObject*>(object);
					if (!named) continue;
					_ordered.push_back(object);
					if (!named->name.get().empty()) _named.emplace(named->name.get(), number);
					const auto* shape = dynamic_cast<const nifly::NiShape*>(object);
					if (!shape) continue;
					if (const auto* ref = shape->ShaderPropertyRef()) if (const auto* shader = Block<nifly::NiObject>(ref->index)) Wear(shader, number);
					if (const auto* ref = shape->AlphaPropertyRef()) if (const auto* alpha = Block<nifly::NiObject>(ref->index)) Wear(alpha, number);
				}
			}

			std::vector<Sequence> Read()
			{
				std::vector<Sequence> sequences;
				Sequence always{ .loops = true };
				std::set<const nifly::NiObject*> seen;
				for (const auto* object : _ordered) {
					const auto* holder = dynamic_cast<const nifly::NiObjectNET*>(object);
					auto* controller = holder ? Block<nifly::NiTimeController>(holder->controllerRef.index) : nullptr;
					for (; controller && seen.insert(controller).second; controller = Block<nifly::NiTimeController>(controller->nextControllerRef.index)) {
						if (auto* manager = dynamic_cast<nifly::NiControllerManager*>(controller)) {
							const auto& palette = Palette(*manager);
							for (auto& ref : manager->controllerSequenceRefs) {
								auto* from = Block<nifly::NiControllerSequence>(ref.index);
								if (!from || !seen.insert(from).second) continue;
								if (auto sequence = SequenceOf(*from, palette); !sequence.motions.empty()) sequences.push_back(std::move(sequence));
							}
						} else {
							Always(*controller, object, always);
						}
					}
				}
				for (const auto& motion : always.motions) if (motion.curve->keys.size() > 1) always.seconds = std::max(always.seconds, motion.timing.Seconds());
				// Without anything that changes it's how the model stands.
				if (always.seconds > 0.0) sequences.push_back(std::move(always));
				return sequences;
			}

		private:
			using Names = std::map<std::string, int>;

			// The most a model may have. The game's have a few hundred; a damaged file can have each of many shapes moved by each of many controllers.
			static constexpr std::size_t kMostMotions = 100000;

			void Wear(const nifly::NiObject* a_property, int a_shape)
			{
				auto& wearers = _wearers[a_property];
				if (wearers.empty()) _ordered.push_back(a_property);
				wearers.push_back(a_shape);
			}

			void Move(Sequence& a_sequence, Moves a_what, int a_node, const CurvePtr& a_curve, const Timing& a_timing)
			{
				if (_motions++ < kMostMotions) a_sequence.motions.push_back({ a_what, a_node, a_curve, a_timing });
			}

			template <class T>
			T* Block(std::uint32_t a_index) const { return a_index == nifly::NIF_NPOS ? nullptr : _nif.GetHeader().GetBlock<T>(a_index); }

			// The names a manager's sequences go by. Managers may share them, and they're read once.
			const Names& Palette(const nifly::NiControllerManager& a_manager)
			{
				const auto [at, added] = _palettes.try_emplace(a_manager.objectPaletteRef.index);
				auto& names = at->second;
				if (!added) return names;
				if (auto* palette = Block<nifly::NiDefaultAVObjectPalette>(a_manager.objectPaletteRef.index)) {
					for (auto& entry : palette->objects) {
						if (const auto number = _nodes.find(Block<nifly::NiObject>(entry.objectRef.index)); number != _nodes.end()) names.emplace(entry.name.get(), number->second);
					}
				}
				return names;
			}

			Sequence SequenceOf(nifly::NiControllerSequence& a_from, const Names& a_palette)
			{
				Sequence sequence{ .name = a_from.name.get().empty() ? "-" : a_from.name.get(), .loops = a_from.cycleType != nifly::CYCLE_CLAMP };
				Timing timing{ .start = a_from.startTime, .stop = a_from.stopTime, .frequency = a_from.frequency, .phase = a_from.startTime,
					.cycle = a_from.cycleType == nifly::CYCLE_REVERSE ? Cycle::Reverse : Cycle::Clamp, .backwards = a_from.playBackwards };
				if (!Sound(timing)) return sequence;
				sequence.seconds = timing.Seconds();
				for (auto& link : a_from.controlledBlocks) {
					const auto* controller = Block<nifly::NiTimeController>(link.controllerRef.index);
					const auto type = controller ? _nif.GetHeader().GetBlockTypeStringById(link.controllerRef.index) : link.ctrlType.get();
					const auto& name = link.nodeName.get();
					std::vector<int> nodes;
					if (const auto known = a_palette.find(name); known != a_palette.end()) nodes = { known->second };
					else if (const auto named = _named.find(name); named != _named.end()) nodes = { named->second };
					Add(sequence, link.interpolatorRef.index, controller, type, nodes, timing);
				}
				return sequence;
			}

			void Always(const nifly::NiTimeController& a_controller, const nifly::NiObject* a_of, Sequence& a_to)
			{
				constexpr std::uint16_t kActive = 1u << 3, kBackwards = 1u << 4;
				const auto* one = dynamic_cast<const nifly::NiSingleInterpController*>(&a_controller);
				if (!one || one->managerControlled || (a_controller.flags & kActive) == 0) return;
				const auto cycle = (a_controller.flags >> 1) & 3u;
				const Timing timing{ .start = a_controller.startTime, .stop = a_controller.stopTime, .frequency = a_controller.frequency, .phase = a_controller.phase,
					.cycle = cycle == 0 ? Cycle::Loop : cycle == 1 ? Cycle::Reverse : Cycle::Clamp, .backwards = (a_controller.flags & kBackwards) != 0 };
				if (!Sound(timing)) return;
				std::vector<int> nodes;
				if (const auto number = _nodes.find(a_of); number != _nodes.end()) nodes = { number->second };
				Add(a_to, one->interpolatorRef.index, &a_controller, const_cast<nifly::NiTimeController&>(a_controller).GetBlockName(), nodes, timing);
			}

			static bool Sound(const Timing& a_timing)
			{
				return IsSaid(a_timing.start) && IsSaid(a_timing.stop) && a_timing.stop >= a_timing.start && std::isfinite(a_timing.phase) && a_timing.frequency > 0.0f && a_timing.frequency < 1e6f;
			}

			// What a controller's variable is, of a shape's shader.
			static std::optional<Moves> LookOf(const nifly::NiTimeController& a_controller)
			{
				if (const auto* color = dynamic_cast<const nifly::BSLightingShaderPropertyColorController*>(&a_controller)) return color->typeOfControlledColor == 0 ? Moves::SpecularColor : Moves::Color;
				if (dynamic_cast<const nifly::BSEffectShaderPropertyColorController*>(&a_controller)) return Moves::Color;
				if (dynamic_cast<const nifly::BSNiAlphaPropertyTestRefController*>(&a_controller)) return Moves::Threshold;
				if (const auto* number = dynamic_cast<const nifly::BSLightingShaderPropertyFloatController*>(&a_controller)) {
					switch (number->typeOfControlledVariable) {
					case 0: return Moves::Refraction;
					case 8: return Moves::EnvironmentScale;
					case 9: return Moves::Glossiness;
					case 10: return Moves::SpecularStrength;
					case 11: return Moves::ColorScale;
					case 12: return Moves::Opacity;
					case 20: return Moves::OffsetU;
					case 21: return Moves::ScaleU;
					case 22: return Moves::OffsetV;
					case 23: return Moves::ScaleV;
					default: return std::nullopt;
					}
				}
				if (const auto* number = dynamic_cast<const nifly::BSEffectShaderPropertyFloatController*>(&a_controller)) {
					constexpr std::array kinds{ Moves::ColorScale, Moves::FalloffStart, Moves::FalloffStop, Moves::FalloffStartOpacity, Moves::FalloffStopOpacity, Moves::Opacity, Moves::OffsetU, Moves::ScaleU,
						Moves::OffsetV, Moves::ScaleV };
					if (number->typeOfControlledVariable < kinds.size()) return kinds[number->typeOfControlledVariable];
				}
				return std::nullopt;
			}

			void Add(Sequence& a_to, std::uint32_t a_interpolator, const nifly::NiTimeController* a_controller, const std::string& a_type, std::vector<int> a_nodes, const Timing& a_timing)
			{
				if (_motions >= kMostMotions) return;
				// What makes particles moves none of the model.
				if (a_type.starts_with("NiPSys") || a_type.starts_with("BSPSys")) return;
				const auto look = a_controller ? LookOf(*a_controller) : std::nullopt;
				if (a_controller && (look || a_type == "NiVisController")) {
					// Nor is what they look like, or whether they're there, the model's.
					const auto* target = Block<nifly::NiObject>(a_controller->targetRef.index);
					if (target && !_wearers.contains(target) && !_nodes.contains(target)) return;
				}
				const auto& said = Interpolated(a_interpolator);
				// The root stands where a reference has it, whatever its controllers say.
				std::erase(a_nodes, 0);
				if (a_type == "NiTransformController" || a_type == "NiMultiTargetTransformController" || a_type == "NiKeyframeController") {
					for (const auto node : a_nodes) for (const auto& [what, curve] : said.place) Move(a_to, what, node, curve, a_timing);
					if (!a_nodes.empty() && !said.place.empty()) return;
				} else if (a_type == "NiVisController") {
					if (said.value) for (const auto node : a_nodes) Move(a_to, Moves::Seen, node, said.value, a_timing);
					if (!a_nodes.empty() && said.value) return;
				} else if (look && said.value) {
					if (const auto wearers = _wearers.find(Block<nifly::NiObject>(a_controller->targetRef.index)); wearers != _wearers.end()) a_nodes = wearers->second;
					for (const auto node : a_nodes) Move(a_to, *look, node, said.value, a_timing);
					if (!a_nodes.empty()) return;
				}
				++a_to.left[a_type];
			}

			// Points of a B-spline, from a place among its data's numbers; null when they aren't there.
			template <class Get>
			CurvePtr SplineOf(const nifly::NiBSplineInterpolator& a_from, std::size_t a_points, std::size_t a_size, std::uint32_t a_at, std::size_t a_each, bool a_turns, const Get& a_number)
			{
				if (a_at >= 0xFFFF || a_points < 4 || a_points > a_size || a_at + a_points * a_each > a_size || !IsSaid(a_from.startTime) || !IsSaid(a_from.stopTime)) return nullptr;
				// Curves have numbers of their own there. In a damaged file each could have all of them.
				constexpr std::size_t kMostShared = 4;
				if (auto& used = _splined[a_from.splineDataRef.index]; (used += a_points * a_each) > a_size * kMostShared) return nullptr;
				auto curve = std::make_shared<Curve>();
				curve->kind = Curve::Kind::Spline;
				curve->turns = a_turns;
				curve->start = a_from.startTime;
				curve->stop = a_from.stopTime;
				curve->keys.resize(a_points);
				for (std::size_t p = 0; p < a_points; ++p) {
					for (std::size_t i = 0; i < a_each; ++i) curve->keys[p].value[i] = a_number(a_at + p * a_each + i);
					if (!AllFinite(curve->keys[p].value)) return nullptr;
				}
				return curve;
			}

			// Each is read once, however many controllers have it.
			const Said& Interpolated(std::uint32_t a_index)
			{
				const auto [at, added] = _said.try_emplace(a_index);
				auto& said = at->second;
				if (!added) return said;
				auto* from = Block<nifly::NiInterpolator>(a_index);
				if (!from) return said;
				const auto place = [&](Moves a_what, CurvePtr a_curve, CurvePtr a_else = {}) {
					if (!a_curve) a_curve = std::move(a_else);
					if (a_curve) said.place.emplace_back(a_what, std::move(a_curve));
				};
				if (const auto* moved = dynamic_cast<const nifly::NiTransformInterpolator*>(from)) {
					CurvePtr where, turned, size;
					auto angles = false;
					// nifly's own NiTransformData is a NiKeyframeData.
					if (const auto* data = Block<nifly::NiKeyframeData>(moved->dataRef.index)) {
						if (const auto [known, first] = _places.try_emplace(data); first) {
							auto& [w, t, s, x, y, z] = known->second;
							w = CurveOf(data->translations);
							s = CurveOf(data->scales);
							if (data->rotationType == nifly::XYZ_ROTATION_KEY) {
								x = CurveOf(data->xRotations);
								y = CurveOf(data->yRotations);
								z = CurveOf(data->zRotations);
							} else {
								t = CurveOf(data->quaternionKeys.size(), data->rotationType, [&](std::size_t i) { return data->quaternionKeys[i]; }, true);
							}
						}
						const auto& known = _places.at(data);
						where = known.where;
						turned = known.turned;
						size = known.size;
						if (angles = known.x || known.y || known.z; angles) {
							place(Moves::TurnX, known.x, Constant({}));
							place(Moves::TurnY, known.y, Constant({}));
							place(Moves::TurnZ, known.z, Constant({}));
						}
					}
					place(Moves::Place, where, Constant(FourOf(moved->translation)));
					if (!angles) place(Moves::Turn, turned, Constant(FourOf(moved->rotation), true));
					place(Moves::Size, size, Constant(FourOf(moved->scale)));
				} else if (const auto* splined = dynamic_cast<const nifly::NiBSplineTransformInterpolator*>(from)) {
					place(Moves::Place, Splined(*splined, splined->translationOffset, 3, 0), Constant(FourOf(splined->translation)));
					place(Moves::Turn, Splined(*splined, splined->rotationOffset, 4, 1), Constant(FourOf(splined->rotation), true));
					place(Moves::Size, Splined(*splined, splined->scaleOffset, 1, 2), Constant(FourOf(splined->scale)));
				} else if (const auto* number = dynamic_cast<const nifly::NiFloatInterpolator*>(from)) {
					if (const auto* data = Block<nifly::NiFloatData>(number->dataRef.index)) said.value = Once(data);
					if (!said.value) said.value = Constant(FourOf(number->floatValue));
				} else if (const auto* point = dynamic_cast<const nifly::NiPoint3Interpolator*>(from)) {
					if (const auto* data = Block<nifly::NiPosData>(point->dataRef.index)) said.value = Once(data);
					if (!said.value) said.value = Constant(FourOf(point->point3Value));
				} else if (const auto* truth = dynamic_cast<const nifly::NiBoolInterpolator*>(from)) {
					if (const auto* data = Block<nifly::NiBoolData>(truth->dataRef.index)) said.value = Once(data);
					// 2 stands for none.
					if (!said.value && truth->boolValue <= 1) said.value = Constant(FourOf(truth->boolValue));
				} else if (const auto* spline = dynamic_cast<const nifly::NiBSplineCompFloatInterpolator*>(from)) {
					if (const auto [data, points] = PointsOf(*spline); data) {
						said.value = SplineOf(*spline, points, data->shortControlPoints.size(), spline->offset, 1, false,
							[&](std::size_t i) { return static_cast<float>(data->shortControlPoints[static_cast<std::uint32_t>(i)]) / 32767.0f * spline->multiplier + spline->bias; });
					}
					if (!said.value) said.value = Constant(FourOf(spline->base));
				}
				return said;
			}

			template <class Data>
			CurvePtr Once(const Data* a_data)
			{
				const auto [at, added] = _values.try_emplace(a_data);
				if (added) {
					at->second = CurveOf(a_data->data);
					if constexpr (std::is_same_v<Data, nifly::NiBoolData>) {
						if (at->second) {
							auto steps = std::make_shared<Curve>(*at->second);
							steps->kind = Curve::Kind::Step;
							at->second = std::move(steps);
						}
					}
				}
				return at->second;
			}

			std::pair<nifly::NiBSplineData*, std::size_t> PointsOf(const nifly::NiBSplineInterpolator& a_from) const
			{
				const auto* basis = Block<nifly::NiBSplineBasisData>(a_from.basisDataRef.index);
				return { basis ? Block<nifly::NiBSplineData>(a_from.splineDataRef.index) : nullptr, basis ? basis->numControlPoints : 0 };
			}

			// a_which: its place, its turn or its size, each packed by a span of its own.
			CurvePtr Splined(const nifly::NiBSplineTransformInterpolator& a_from, std::uint32_t a_at, std::size_t a_each, int a_which)
			{
				const auto [data, points] = PointsOf(a_from);
				if (!data) return nullptr;
				if (const auto* packed = dynamic_cast<const nifly::NiBSplineCompTransformInterpolator*>(&a_from)) {
					const auto bias = a_which == 0 ? packed->translationBias : a_which == 1 ? packed->rotationBias : packed->scaleBias;
					const auto span = a_which == 0 ? packed->translationMultiplier : a_which == 1 ? packed->rotationMultiplier : packed->scaleMultiplier;
					return SplineOf(a_from, points, data->shortControlPoints.size(), a_at, a_each, a_which == 1,
						[&](std::size_t i) { return static_cast<float>(data->shortControlPoints[static_cast<std::uint32_t>(i)]) / 32767.0f * span + bias; });
				}
				return SplineOf(a_from, points, data->floatControlPoints.size(), a_at, a_each, a_which == 1, [&](std::size_t i) { return data->floatControlPoints[static_cast<std::uint32_t>(i)]; });
			}

			struct Places
			{
				CurvePtr where, turned, size, x, y, z;
			};

			nifly::NifFile& _nif;
			const std::map<const nifly::NiObject*, int>& _nodes;
			std::vector<const nifly::NiObject*> _ordered;  // what can have controllers
			Names _named;
			std::map<std::uint32_t, Names> _palettes;
			std::map<const nifly::NiObject*, std::vector<int>> _wearers;  // the shapes a shader or its opacity is of
			std::map<std::uint32_t, Said> _said;
			std::map<const nifly::NiObject*, Places> _places;
			std::map<const nifly::NiObject*, CurvePtr> _values;
			std::map<std::uint32_t, std::size_t> _splined;  // how many of a spline data's numbers were read
			std::size_t _motions{ 0 };
		};
	}

	std::vector<Sequence> ReadSequences(nifly::NifFile& a_nif, const std::map<const nifly::NiObject*, int>& a_nodes) { return Reader(a_nif, a_nodes).Read(); }
}
