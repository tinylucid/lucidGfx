#pragma once

#include "shadercook/shaderBatch.h"


// Cooks once, then again whenever a shader or one of its includes changes. Only returns on failure.
bool shaderWatch(const ShaderBatchDesc &desc);
