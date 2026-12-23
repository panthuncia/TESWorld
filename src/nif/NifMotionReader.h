#pragma once

#include "tesworld/NifMotion.h"

#include <map>
#include <vector>

namespace nifly
{
	class NifFile;
	class NiObject;
}

namespace tesworld::nif
{
	// The sequences of a model that move something, and last what goes on all the time. a_nodes: the numbers of its nodes and
	// shapes. The work and what's kept are bounded by the file's size.
	[[nodiscard]] std::vector<Sequence> ReadSequences(nifly::NifFile& a_nif, const std::map<const nifly::NiObject*, int>& a_nodes);
}
