// The global descriptor heap, viewed as one array per resource type. gfx maps every binding of set 0 to the start of
// the heap, so an index from gfxGetSampledIndex or gfxGetStorageIndex is valid in the array of the matching type.
// Keep DescriptorHeapBindingCount in gfx.cpp in sync.
[[vk::binding(0, 0)]] Texture2D<uint2> g_sampledUint2[];
[[vk::binding(1, 0)]] RWTexture2D<float4> g_storageFloat4[];
