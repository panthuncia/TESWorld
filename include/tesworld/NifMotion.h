#pragma once

#include "tesworld/Math.h"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

// What a model moves by itself: its controllers' sequences and what goes on all the time, as numbers over time. Particles
// aren't among it.
namespace tesworld::nif
{
	struct Node;
	struct Shader;

	// Up to four numbers over time, as an interpolator or its data has them.
	struct Curve
	{
		enum class Kind : std::uint8_t
		{
			Step,    // a key's holds until the next
			Linear,
			Smooth,  // by each key's tangents, which are for the whole way to the next one
			Spline,  // the keys are the points of a uniform cubic B-spline over start to stop, and have no time
		};
		struct Key
		{
			float time{ 0.0f };
			std::array<float, 4> value{}, in{}, out{};
		};

		Kind kind{ Kind::Linear };
		bool turns{ false };  // they're a quaternion's w, x, y and z
		std::vector<Key> keys;  // finite, by time
		float start{ 0.0f }, stop{ 0.0f };

		// Before the first key it's as there, and after the last. a_time is a number.
		[[nodiscard]] std::array<float, 4> At(float a_time) const;
	};

	enum class Cycle : std::uint8_t
	{
		Loop,
		Reverse,  // there and back
		Clamp,
	};

	// When of its curves a controller is at.
	struct Timing
	{
		float start{ 0.0f }, stop{ 0.0f }, frequency{ 1.0f }, phase{ 0.0f };
		Cycle cycle{ Cycle::Clamp };
		bool backwards{ false };

		[[nodiscard]] float At(double a_seconds) const;
		// How long until it's as it was, in seconds; 0 for what doesn't change.
		[[nodiscard]] double Seconds() const;
	};

	// What a curve moves: a node of the model where its parent has it, or how a shape's shader has it look.
	enum class Moves : std::uint8_t
	{
		Place,
		Size,
		Turn,
		TurnX,  // angles, about X first, then Y, then Z
		TurnY,
		TurnZ,
		Seen,
		Color,  // the light it gives, or an effect's own colour, and what that's times
		ColorScale,
		SpecularColor,
		SpecularStrength,
		Glossiness,
		EnvironmentScale,
		Refraction,
		Opacity,
		Threshold,
		OffsetU,
		OffsetV,
		ScaleU,
		ScaleV,
		FalloffStart,
		FalloffStop,
		FalloffStartOpacity,
		FalloffStopOpacity,
	};

	struct Motion
	{
		Moves what{ Moves::Place };
		int node{ 0 };  // of Model::nodes
		std::shared_ptr<const Curve> curve;
		Timing timing;
	};

	struct Sequence
	{
		std::string name;     // empty for what goes on all the time
		double seconds{ 0.0 };
		bool loops{ false };
		std::vector<Motion> motions;
		std::map<std::string, std::uint32_t> left;  // what it moves that isn't read, by the controller's type
	};

	// A sequence, and how far in it is.
	struct Played
	{
		const Sequence* sequence{ nullptr };
		double seconds{ 0.0 };
	};

	// Where a model's nodes are, each as its parent has it. Of several sequences the last says. What isn't seen has no size.
	[[nodiscard]] std::vector<Transform> NodesAt(std::span<const Node> a_nodes, std::span<const Played> a_played);
	// Changes how shapes look to how they do then. a_shaders: by the shapes' nodes.
	void LooksAt(std::span<const Played> a_played, std::map<int, Shader>& a_shaders);
}
