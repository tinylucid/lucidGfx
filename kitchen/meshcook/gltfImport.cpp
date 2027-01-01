#include "meshcook/gltfImport.h"

#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
#include <map>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <tuple>
#include <utility>


static constexpr f64 ShearTolerance = 1.0e-3;
static constexpr f32 DielectricSpecular = 0.04f;
static constexpr f32 EndIlluminance = 5.0f; // Lux at which lights without a range end, as those of the Bistro do.
static constexpr f32 MinSpotCosDifference = 0.001f;
static constexpr f64 StretchStep = 1.0e-4; // Stretches that round to the same step share a mesh.

struct NodeTransform
{
    f64 position[3];
    f32 rotation[4];
    f32 scale;
    i32 stretch[3]; // Scale per axis relative to scale, in StretchStep. Negative if mirrored.
};

// glTF mesh, primitive and stretch.
using MeshKey = std::tuple<usize, usize, i32, i32, i32>;

struct ImportState
{
    const cgltf_data *pData;
    SourceScene *pScene;
    std::map<MeshKey, u32> meshIndices;
};

static bool convertScene(const cgltf_data &data, SourceScene *pOutScene);
static bool addMaterials(const cgltf_data &data, SourceScene *pOutScene);
static bool convertMaterial(const cgltf_data &data, const cgltf_material &source, AssetPakMaterial *pOutMaterial);
static AssetPakMaterial makeDefaultMaterial();
static bool convertTexture(const cgltf_data &data, const cgltf_texture_view &view, u32 *pOutTexture);
static bool convertPrimitive(const cgltf_primitive &primitive, IndexedMesh *pOutMesh);
static bool readAttribute(const cgltf_accessor *pAccessor, usize vertexCount, u32 componentCount,
                          std::vector<f32> *pOutValues);
static bool addNodes(const cgltf_node &node, ImportState *pState);
static void addCamera(const NodeTransform &transform, SourceScene *pOutScene);
static bool addLight(const cgltf_node &node, SourceScene *pOutScene);
static bool addInstance(const cgltf_mesh &mesh, usize primitiveIndex, const NodeTransform &transform,
                        ImportState *pState);
static bool findOrAddMesh(const cgltf_mesh &mesh, usize primitiveIndex, const NodeTransform &transform,
                          ImportState *pState, u32 *pOutMeshIndex);
static void stretchMesh(const i32 *pStretch, IndexedMesh *pMesh);
static bool convertTransform(const cgltf_node &node, NodeTransform *pOutTransform);
static void convertRotation(const f64 axes[3][3], f32 *pOutQuaternion);
static f64 dot(const f64 *pA, const f64 *pB);

bool gltfImport(const char *pPath, SourceScene *pOutScene)
{
    const cgltf_options options{};
    cgltf_data *pData = nullptr;
    if (cgltf_parse_file(&options, pPath, &pData) != cgltf_result_success)
    {
        fprintf(stderr, "Failed to read '%s'.\n", pPath);
        return false;
    }

    bool ok = (cgltf_load_buffers(&options, pData, pPath) == cgltf_result_success) &&
              (cgltf_validate(pData) == cgltf_result_success);
    if (!ok)
    {
        fprintf(stderr, "'%s' has missing buffers or is invalid.\n", pPath);
    }
    ok = ok && convertScene(*pData, pOutScene);
    cgltf_free(pData);
    return ok;
}

static bool convertScene(const cgltf_data &data, SourceScene *pOutScene)
{
    const cgltf_scene *pScene = (data.scene != nullptr) ? data.scene : data.scenes;
    if (pScene == nullptr)
    {
        fprintf(stderr, "The file contains no scene.\n");
        return false;
    }

    pOutScene->textureCount = static_cast<u32>(data.textures_count);
    if (!addMaterials(data, pOutScene))
    {
        return false;
    }
    ImportState state{};
    state.pData = &data;
    state.pScene = pOutScene;
    for (usize i = 0u; i < pScene->nodes_count; i += 1u)
    {
        if (!addNodes(*pScene->nodes[i], &state))
        {
            return false;
        }
    }

    if (pOutScene->instances.empty())
    {
        fprintf(stderr, "The scene contains no meshes.\n");
        return false;
    }
    return true;
}

// Keeps the indices of the file. A default material for primitives without one follows at the end.
static bool addMaterials(const cgltf_data &data, SourceScene *pOutScene)
{
    for (usize i = 0u; i < data.materials_count; i += 1u)
    {
        AssetPakMaterial material{};
        if (!convertMaterial(data, data.materials[i], &material))
        {
            fprintf(stderr, "Material '%s' uses a second set of texture coordinates or texture transforms.\n",
                    (data.materials[i].name != nullptr) ? data.materials[i].name : "");
            return false;
        }
        pOutScene->materials.push_back(material);
    }
    pOutScene->materials.push_back(makeDefaultMaterial());
    return true;
}

static bool convertMaterial(const cgltf_data &data, const cgltf_material &source, AssetPakMaterial *pOutMaterial)
{
    AssetPakMaterial material = makeDefaultMaterial();
    material.alphaCutoff = source.alpha_cutoff;
    material.transmission = source.has_transmission ? source.transmission.transmission_factor : 0.0f;
    material.flags |= source.double_sided ? AssetMaterialFlagDoubleSided : 0u;
    material.flags |= (source.alpha_mode == cgltf_alpha_mode_mask) ? AssetMaterialFlagAlphaMask : 0u;
    material.flags |= (source.alpha_mode == cgltf_alpha_mode_blend) ? AssetMaterialFlagAlphaBlend : 0u;
    memcpy(material.emissive, source.emissive_factor, sizeof(material.emissive));

    bool ok = convertTexture(data, source.normal_texture, &material.normalTexture) &&
              convertTexture(data, source.emissive_texture, &material.emissiveTexture);
    if (source.has_pbr_specular_glossiness)
    {
        const cgltf_pbr_specular_glossiness &pbr = source.pbr_specular_glossiness;
        memcpy(material.diffuse, pbr.diffuse_factor, sizeof(material.diffuse));
        memcpy(material.specular, pbr.specular_factor, sizeof(material.specular));
        material.alpha = pbr.diffuse_factor[3];
        material.glossiness = pbr.glossiness_factor;
        ok = ok && convertTexture(data, pbr.diffuse_texture, &material.diffuseTexture) &&
             convertTexture(data, pbr.specular_glossiness_texture, &material.specularTexture);
    }
    else if (source.has_pbr_metallic_roughness)
    {
        // The factors convert exactly. A metallic-roughness texture would need another shader path.
        const cgltf_pbr_metallic_roughness &pbr = source.pbr_metallic_roughness;
        for (u32 i = 0u; i < 3u; i += 1u)
        {
            material.diffuse[i] = pbr.base_color_factor[i] * (1.0f - pbr.metallic_factor);
            material.specular[i] = (DielectricSpecular * (1.0f - pbr.metallic_factor)) +
                                   (pbr.base_color_factor[i] * pbr.metallic_factor);
        }
        material.alpha = pbr.base_color_factor[3];
        material.glossiness = 1.0f - pbr.roughness_factor;
        ok = ok && convertTexture(data, pbr.base_color_texture, &material.diffuseTexture);
        if (pbr.metallic_roughness_texture.texture != nullptr)
        {
            fprintf(stderr, "Warning: ignoring the metallic-roughness texture of material '%s'.\n",
                    (source.name != nullptr) ? source.name : "");
        }
    }

    *pOutMaterial = material;
    return ok;
}

static AssetPakMaterial makeDefaultMaterial()
{
    AssetPakMaterial material{};
    for (u32 i = 0u; i < 3u; i += 1u)
    {
        material.diffuse[i] = 1.0f;
        material.specular[i] = DielectricSpecular;
    }
    material.alpha = 1.0f;
    material.diffuseTexture = AssetInvalidTexture;
    material.specularTexture = AssetInvalidTexture;
    material.normalTexture = AssetInvalidTexture;
    material.emissiveTexture = AssetInvalidTexture;
    return material;
}

static bool convertTexture(const cgltf_data &data, const cgltf_texture_view &view, u32 *pOutTexture)
{
    if (view.texture == nullptr)
    {
        return true;
    }
    *pOutTexture = static_cast<u32>(cgltf_texture_index(&data, view.texture));
    return (view.texcoord == 0) && !view.has_transform;
}

static bool convertPrimitive(const cgltf_primitive &primitive, IndexedMesh *pOutMesh)
{
    const cgltf_accessor *pPositions = nullptr;
    const cgltf_accessor *pNormals = nullptr;
    const cgltf_accessor *pTexCoords = nullptr;
    for (usize i = 0u; i < primitive.attributes_count; i += 1u)
    {
        const cgltf_attribute &attribute = primitive.attributes[i];
        if (attribute.index != 0)
        {
            continue;
        }
        pPositions = (attribute.type == cgltf_attribute_type_position) ? attribute.data : pPositions;
        pNormals = (attribute.type == cgltf_attribute_type_normal) ? attribute.data : pNormals;
        pTexCoords = (attribute.type == cgltf_attribute_type_texcoord) ? attribute.data : pTexCoords;
    }

    if ((primitive.type != cgltf_primitive_type_triangles) || (primitive.indices == nullptr) ||
        primitive.has_draco_mesh_compression || (pPositions == nullptr) || (pNormals == nullptr))
    {
        fprintf(stderr, "Only uncompressed indexed triangles with normals are supported.\n");
        return false;
    }

    const usize vertexCount = pPositions->count;
    std::vector<f32> positions;
    std::vector<f32> normals;
    std::vector<f32> texCoords(vertexCount * 2u);
    if (!readAttribute(pPositions, vertexCount, 3u, &positions) ||
        !readAttribute(pNormals, vertexCount, 3u, &normals) ||
        ((pTexCoords != nullptr) && !readAttribute(pTexCoords, vertexCount, 2u, &texCoords)))
    {
        return false;
    }

    pOutMesh->vertices.resize(vertexCount);
    for (usize i = 0u; i < vertexCount; i += 1u)
    {
        GpuVertex vertex{};
        vertex.positionX = positions[i * 3u];
        vertex.positionY = positions[(i * 3u) + 1u];
        vertex.positionZ = positions[(i * 3u) + 2u];
        vertex.normalX = normals[i * 3u];
        vertex.normalY = normals[(i * 3u) + 1u];
        vertex.normalZ = normals[(i * 3u) + 2u];
        vertex.texCoordU = texCoords[i * 2u];
        vertex.texCoordV = texCoords[(i * 2u) + 1u];
        pOutMesh->vertices[i] = vertex;
    }

    const usize indexCount = primitive.indices->count - (primitive.indices->count % 3u);
    pOutMesh->indices.resize(indexCount);
    for (usize i = 0u; i < indexCount; i += 1u)
    {
        const usize index = cgltf_accessor_read_index(primitive.indices, i);
        if (index >= vertexCount)
        {
            fprintf(stderr, "A vertex index is out of range.\n");
            return false;
        }
        pOutMesh->indices[i] = static_cast<u32>(index);
    }
    return indexCount > 0u;
}

static bool readAttribute(const cgltf_accessor *pAccessor, usize vertexCount, u32 componentCount,
                          std::vector<f32> *pOutValues)
{
    const usize valueCount = vertexCount * componentCount;
    pOutValues->resize(valueCount);
    if ((pAccessor->count != vertexCount) || (cgltf_num_components(pAccessor->type) != componentCount) ||
        (cgltf_accessor_unpack_floats(pAccessor, pOutValues->data(), valueCount) != valueCount))
    {
        fprintf(stderr, "A vertex attribute has an unexpected format.\n");
        return false;
    }

    for (const f32 value : *pOutValues)
    {
        if (!isfinite(value))
        {
            fprintf(stderr, "A vertex attribute contains a non-finite value.\n");
            return false;
        }
    }
    return true;
}

static bool addNodes(const cgltf_node &node, ImportState *pState)
{
    if ((node.mesh != nullptr) || (node.camera != nullptr))
    {
        NodeTransform transform{};
        if (node.has_mesh_gpu_instancing || !convertTransform(node, &transform))
        {
            fprintf(stderr, "Node '%s' uses GPU instancing or a transform with shear.\n",
                    (node.name != nullptr) ? node.name : "");
            return false;
        }

        if ((node.camera != nullptr) && !pState->pScene->hasCamera)
        {
            addCamera(transform, pState->pScene);
        }
        const usize primitiveCount = (node.mesh != nullptr) ? node.mesh->primitives_count : 0u;
        for (usize i = 0u; i < primitiveCount; i += 1u)
        {
            if (!addInstance(*node.mesh, i, transform, pState))
            {
                return false;
            }
        }
    }

    if ((node.light != nullptr) && !addLight(node, pState->pScene))
    {
        fprintf(stderr, "The light of node '%s' is invalid.\n", (node.name != nullptr) ? node.name : "");
        return false;
    }

    for (usize i = 0u; i < node.children_count; i += 1u)
    {
        if (!addNodes(*node.children[i], pState))
        {
            return false;
        }
    }
    return true;
}

static void addCamera(const NodeTransform &transform, SourceScene *pOutScene)
{
    pOutScene->hasCamera = true;
    memcpy(pOutScene->cameraPosition, transform.position, sizeof(pOutScene->cameraPosition));
    memcpy(pOutScene->cameraRotation, transform.rotation, sizeof(pOutScene->cameraRotation));
}

// Lights shine along the -Z axis of their node. Its scale does not matter.
static bool addLight(const cgltf_node &node, SourceScene *pOutScene)
{
    const cgltf_light &source = *node.light;
    f32 matrix[16]; // Column-major.
    cgltf_node_transform_world(&node, matrix);
    const f32 axisLength = sqrtf((matrix[8] * matrix[8]) + (matrix[9] * matrix[9]) + (matrix[10] * matrix[10]));

    AssetPakLight light{};
    bool isValid = (axisLength > 0.0f) && isfinite(axisLength) && (source.range >= 0.0f) && isfinite(source.range);
    for (u32 i = 0u; i < 3u; i += 1u)
    {
        light.position[i] = static_cast<f64>(matrix[12u + i]);
        light.direction[i] = -matrix[8u + i] / axisLength;
        light.intensity[i] = source.color[i] * source.intensity;
        isValid = isValid && isfinite(light.position[i]) && isfinite(light.intensity[i]) &&
                  (light.intensity[i] >= 0.0f);
    }
    if (!isValid)
    {
        return false;
    }

    const f32 maxIntensity = fmaxf(light.intensity[0], fmaxf(light.intensity[1], light.intensity[2]));
    if (maxIntensity == 0.0f)
    {
        return true;
    }

    if (source.type == cgltf_light_type_directional)
    {
        if (pOutScene->hasSun)
        {
            fprintf(stderr, "Skipping light '%s', as there can only be one directional light.\n",
                    (source.name != nullptr) ? source.name : "");
            return true;
        }
        pOutScene->hasSun = true;
        memcpy(pOutScene->sunDirection, light.direction, sizeof(pOutScene->sunDirection));
        memcpy(pOutScene->sunIlluminance, light.intensity, sizeof(pOutScene->sunIlluminance));
        return true;
    }

    light.range = (source.range > 0.0f) ? source.range : sqrtf(maxIntensity / EndIlluminance);
    light.spotOffset = 1.0f;
    if (source.type == cgltf_light_type_spot)
    {
        const f32 cosOuter = cosf(source.spot_outer_cone_angle);
        light.spotScale = 1.0f / fmaxf(cosf(source.spot_inner_cone_angle) - cosOuter, MinSpotCosDifference);
        light.spotOffset = -cosOuter * light.spotScale;
    }
    pOutScene->lights.push_back(light);
    return true;
}

static bool addInstance(const cgltf_mesh &mesh, usize primitiveIndex, const NodeTransform &transform,
                        ImportState *pState)
{
    const cgltf_data &data = *pState->pData;
    const cgltf_material *pMaterial = mesh.primitives[primitiveIndex].material;

    AssetPakInstance instance{};
    if (!findOrAddMesh(mesh, primitiveIndex, transform, pState, &instance.meshIndex))
    {
        return false;
    }
    memcpy(instance.position, transform.position, sizeof(instance.position));
    memcpy(instance.rotation, transform.rotation, sizeof(instance.rotation));
    instance.scale = transform.scale;
    instance.materialIndex = static_cast<u32>((pMaterial != nullptr) ? cgltf_material_index(&data, pMaterial)
                                                                     : data.materials_count);
    pState->pScene->instances.push_back(instance);
    return true;
}

static bool findOrAddMesh(const cgltf_mesh &mesh, usize primitiveIndex, const NodeTransform &transform,
                          ImportState *pState, u32 *pOutMeshIndex)
{
    const usize sourceIndex = cgltf_mesh_index(pState->pData, &mesh);
    const MeshKey key(sourceIndex, primitiveIndex, transform.stretch[0], transform.stretch[1], transform.stretch[2]);
    const auto found = pState->meshIndices.find(key);
    if (found != pState->meshIndices.end())
    {
        *pOutMeshIndex = found->second;
        return true;
    }

    IndexedMesh converted;
    if (!convertPrimitive(mesh.primitives[primitiveIndex], &converted))
    {
        fprintf(stderr, "Cannot convert primitive %zu of mesh %zu ('%s').\n", primitiveIndex, sourceIndex,
                (mesh.name != nullptr) ? mesh.name : "");
        return false;
    }
    stretchMesh(transform.stretch, &converted);

    *pOutMeshIndex = static_cast<u32>(pState->pScene->meshes.size());
    pState->pScene->meshes.push_back(converted);
    pState->meshIndices.emplace(key, *pOutMeshIndex);
    return true;
}

static void stretchMesh(const i32 *pStretch, IndexedMesh *pMesh)
{
    const i32 unstretched = static_cast<i32>(lround(1.0 / StretchStep));
    if ((pStretch[0] == unstretched) && (pStretch[1] == unstretched) && (pStretch[2] == unstretched))
    {
        return;
    }

    const f32 stretchX = static_cast<f32>(pStretch[0] * StretchStep);
    const f32 stretchY = static_cast<f32>(pStretch[1] * StretchStep);
    const f32 stretchZ = static_cast<f32>(pStretch[2] * StretchStep);
    for (GpuVertex &vertex : pMesh->vertices)
    {
        vertex.positionX *= stretchX;
        vertex.positionY *= stretchY;
        vertex.positionZ *= stretchZ;

        // Normals transform with the inverse transpose.
        const f32 normalX = vertex.normalX / stretchX;
        const f32 normalY = vertex.normalY / stretchY;
        const f32 normalZ = vertex.normalZ / stretchZ;
        const f32 length = sqrtf((normalX * normalX) + (normalY * normalY) + (normalZ * normalZ));
        const f32 inverseLength = (length > 0.0f) ? (1.0f / length) : 0.0f;
        vertex.normalX = normalX * inverseLength;
        vertex.normalY = normalY * inverseLength;
        vertex.normalZ = normalZ * inverseLength;
    }

    // Mirroring turns front faces into back faces.
    const bool isMirrored = (stretchX * stretchY * stretchZ) < 0.0f;
    for (usize i = 0u; isMirrored && (i < pMesh->indices.size()); i += 3u)
    {
        std::swap(pMesh->indices[i + 1u], pMesh->indices[i + 2u]);
    }
}

// Splits the world transform into translation, rotation, uniform scale and the remaining stretch.
static bool convertTransform(const cgltf_node &node, NodeTransform *pOutTransform)
{
    f32 matrix[16]; // Column-major.
    cgltf_node_transform_world(&node, matrix);

    f64 axes[3][3];
    f64 scales[3];
    for (u32 i = 0u; i < 3u; i += 1u)
    {
        for (u32 j = 0u; j < 3u; j += 1u)
        {
            axes[i][j] = static_cast<f64>(matrix[(i * 4u) + j]);
        }
        scales[i] = sqrt(dot(axes[i], axes[i]));
        pOutTransform->position[i] = static_cast<f64>(matrix[12u + i]);
        if (!(scales[i] > 0.0) || !isfinite(scales[i]) || !isfinite(pOutTransform->position[i]))
        {
            return false;
        }
        for (u32 j = 0u; j < 3u; j += 1u)
        {
            axes[i][j] /= scales[i];
        }
    }

    for (u32 i = 0u; i < 3u; i += 1u)
    {
        if (fabs(dot(axes[i], axes[(i + 1u) % 3u])) > ShearTolerance)
        {
            return false;
        }
    }

    // A rotation cannot mirror, so a mirrored transform becomes a rotation and a negative stretch.
    const f64 crossXy[3] = { (axes[0][1] * axes[1][2]) - (axes[0][2] * axes[1][1]),
                             (axes[0][2] * axes[1][0]) - (axes[0][0] * axes[1][2]),
                             (axes[0][0] * axes[1][1]) - (axes[0][1] * axes[1][0]) };
    if (dot(crossXy, axes[2]) < 0.0)
    {
        scales[0] = -scales[0];
        for (u32 j = 0u; j < 3u; j += 1u)
        {
            axes[0][j] = -axes[0][j];
        }
    }

    const f64 scale = (fabs(scales[0]) + scales[1] + scales[2]) / 3.0;
    for (u32 i = 0u; i < 3u; i += 1u)
    {
        pOutTransform->stretch[i] = static_cast<i32>(lround(scales[i] / (scale * StretchStep)));
        if (pOutTransform->stretch[i] == 0)
        {
            return false;
        }
    }
    convertRotation(axes, pOutTransform->rotation);
    pOutTransform->scale = static_cast<f32>(scale);
    return true;
}

// Shepperd's method: starts from the largest component, which keeps the division well conditioned.
static void convertRotation(const f64 axes[3][3], f32 *pOutQuaternion)
{
    const f64 trace = axes[0][0] + axes[1][1] + axes[2][2];
    f64 quaternion[4];
    if (trace > 0.0)
    {
        quaternion[3] = 1.0 + trace;
        quaternion[0] = axes[1][2] - axes[2][1];
        quaternion[1] = axes[2][0] - axes[0][2];
        quaternion[2] = axes[0][1] - axes[1][0];
    }
    else
    {
        u32 i = (axes[1][1] > axes[0][0]) ? 1u : 0u;
        i = (axes[2][2] > axes[i][i]) ? 2u : i;
        const u32 j = (i + 1u) % 3u;
        const u32 k = (i + 2u) % 3u;
        quaternion[i] = 1.0 + axes[i][i] - axes[j][j] - axes[k][k];
        quaternion[j] = axes[i][j] + axes[j][i];
        quaternion[k] = axes[i][k] + axes[k][i];
        quaternion[3] = axes[j][k] - axes[k][j];
    }

    const f64 length = sqrt((quaternion[0] * quaternion[0]) + (quaternion[1] * quaternion[1]) +
                            (quaternion[2] * quaternion[2]) + (quaternion[3] * quaternion[3]));
    for (u32 i = 0u; i < 4u; i += 1u)
    {
        pOutQuaternion[i] = static_cast<f32>(quaternion[i] / length);
    }
}

static f64 dot(const f64 *pA, const f64 *pB)
{
    return (pA[0] * pB[0]) + (pA[1] * pB[1]) + (pA[2] * pB[2]);
}
