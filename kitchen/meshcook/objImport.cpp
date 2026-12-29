#include "meshcook/objImport.h"

#define FAST_OBJ_IMPLEMENTATION
#include <fast_obj.h>
#include <math.h>
#include <meshoptimizer.h>
#include <stdio.h>


struct Normal
{
    f64 x;
    f64 y;
    f64 z;
};

static bool convertObj(const fastObjMesh &obj, const char *pPath, IndexedMesh *pOutMesh);
static bool validateObj(const fastObjMesh &obj, const char *pPath);
static bool triangulateFaces(const fastObjMesh &obj, const std::vector<u32> &positionRemap,
                             std::vector<fastObjIndex> *pOutCorners);
static void buildVertices(const fastObjMesh &obj, const std::vector<u32> &positionRemap,
                          const std::vector<fastObjIndex> &corners, IndexedMesh *pOutMesh);
static bool hasUsableNormal(const fastObjMesh &obj, u32 normalIndex);
static std::vector<Normal> computeSmoothNormals(const fastObjMesh &obj, const std::vector<u32> &positionRemap,
                                                const std::vector<fastObjIndex> &corners);
static Normal normalizeOrUp(const Normal &normal);
static void weldVertices(IndexedMesh *pMesh);

bool objImport(const char *pPath, IndexedMesh *pOutMesh)
{
    fastObjMesh *pObj = fast_obj_read(pPath);
    if (pObj == nullptr)
    {
        fprintf(stderr, "Failed to read '%s'.\n", pPath);
        return false;
    }

    const bool ok = convertObj(*pObj, pPath, pOutMesh);
    fast_obj_destroy(pObj);
    return ok;
}

static bool convertObj(const fastObjMesh &obj, const char *pPath, IndexedMesh *pOutMesh)
{
    if (!validateObj(obj, pPath))
    {
        return false;
    }

    // Exporters may duplicate positions along seams; connectivity and smoothing must ignore that.
    std::vector<u32> positionRemap(obj.position_count);
    meshopt_generatePositionRemap(positionRemap.data(), obj.positions, obj.position_count, sizeof(f32) * 3u);

    std::vector<fastObjIndex> corners;
    if (!triangulateFaces(obj, positionRemap, &corners))
    {
        fprintf(stderr, "'%s' exceeds the 32-bit index limit.\n", pPath);
        return false;
    }
    if (corners.empty())
    {
        fprintf(stderr, "'%s' contains no usable triangles.\n", pPath);
        return false;
    }

    buildVertices(obj, positionRemap, corners, pOutMesh);
    weldVertices(pOutMesh);
    return true;
}

static bool validateObj(const fastObjMesh &obj, const char *pPath)
{
    for (usize i = 0u; i < static_cast<usize>(obj.position_count) * 3u; i += 1u)
    {
        if (!isfinite(obj.positions[i]))
        {
            fprintf(stderr, "'%s' contains a non-finite position.\n", pPath);
            return false;
        }
    }

    for (usize i = 0u; i < static_cast<usize>(obj.texcoord_count) * 2u; i += 1u)
    {
        if (!isfinite(obj.texcoords[i]))
        {
            fprintf(stderr, "'%s' contains a non-finite texture coordinate.\n", pPath);
            return false;
        }
    }

    // fast_obj keeps the indices of a malformed face without recording the face, which shifts all later faces.
    u64 faceVertexCount = 0u;
    for (u32 i = 0u; i < obj.face_count; i += 1u)
    {
        faceVertexCount += obj.face_vertices[i];
    }
    if (faceVertexCount != obj.index_count)
    {
        fprintf(stderr, "'%s' contains a malformed face.\n", pPath);
        return false;
    }

    // Position 0 is fast_obj's dummy entry; for texcoords and normals 0 means "not present".
    for (u32 i = 0u; i < obj.index_count; i += 1u)
    {
        const fastObjIndex &index = obj.indices[i];
        const bool isInRange = (index.p != 0u) && (index.p < obj.position_count) &&
                               (index.t < obj.texcoord_count) && (index.n < obj.normal_count);
        if (!isInRange)
        {
            fprintf(stderr, "'%s' contains an out-of-range face index.\n", pPath);
            return false;
        }
    }

    return true;
}

static bool triangulateFaces(const fastObjMesh &obj, const std::vector<u32> &positionRemap,
                             std::vector<fastObjIndex> *pOutCorners)
{
    u64 maxCornerCount = 0u;
    for (u32 i = 0u; i < obj.face_count; i += 1u)
    {
        const u32 vertexCount = obj.face_vertices[i];
        maxCornerCount += (vertexCount >= 3u) ? (static_cast<u64>(vertexCount - 2u) * 3u) : 0u;
    }
    if (maxCornerCount > UINT32_MAX)
    {
        return false;
    }
    pOutCorners->reserve(maxCornerCount);

    const fastObjIndex *pFace = obj.indices;
    for (u32 i = 0u; i < obj.face_count; i += 1u)
    {
        const u32 vertexCount = obj.face_vertices[i];
        const bool isLine = (obj.face_lines != nullptr) && (obj.face_lines[i] != 0u);
        for (u32 j = 2u; (j < vertexCount) && !isLine; j += 1u)
        {
            const u32 position0 = positionRemap[pFace[0].p];
            const u32 position1 = positionRemap[pFace[j - 1u].p];
            const u32 position2 = positionRemap[pFace[j].p];
            const bool isDegenerate = (position0 == position1) || (position1 == position2) || (position2 == position0);
            if (!isDegenerate)
            {
                pOutCorners->push_back(pFace[0]);
                pOutCorners->push_back(pFace[j - 1u]);
                pOutCorners->push_back(pFace[j]);
            }
        }
        pFace += vertexCount;
    }

    return true;
}

static void buildVertices(const fastObjMesh &obj, const std::vector<u32> &positionRemap,
                          const std::vector<fastObjIndex> &corners, IndexedMesh *pOutMesh)
{
    // Deduplicating the 12-byte index tuples first avoids expanding every corner to a full vertex.
    pOutMesh->indices.resize(corners.size());
    const usize vertexCount = meshopt_generateVertexRemap(pOutMesh->indices.data(), nullptr, corners.size(),
                                                          corners.data(), corners.size(), sizeof(fastObjIndex));
    std::vector<fastObjIndex> uniqueCorners(vertexCount);
    meshopt_remapVertexBuffer(uniqueCorners.data(), corners.data(), corners.size(), sizeof(fastObjIndex),
                              pOutMesh->indices.data());

    bool needsSmoothNormals = false;
    for (const fastObjIndex &corner : uniqueCorners)
    {
        needsSmoothNormals = needsSmoothNormals || !hasUsableNormal(obj, corner.n);
    }

    std::vector<Normal> smoothNormals;
    if (needsSmoothNormals)
    {
        smoothNormals = computeSmoothNormals(obj, positionRemap, corners);
    }

    pOutMesh->vertices.resize(vertexCount);
    for (usize i = 0u; i < vertexCount; i += 1u)
    {
        const fastObjIndex &corner = uniqueCorners[i];
        const f32 *pPosition = obj.positions + (static_cast<usize>(corner.p) * 3u);

        Normal normal{};
        if (hasUsableNormal(obj, corner.n))
        {
            const f32 *pNormal = obj.normals + (static_cast<usize>(corner.n) * 3u);
            normal = Normal{ pNormal[0], pNormal[1], pNormal[2] };
        }
        else
        {
            normal = smoothNormals[positionRemap[corner.p]];
        }
        normal = normalizeOrUp(normal);

        GpuVertex vertex{};
        vertex.positionX = pPosition[0];
        vertex.positionY = pPosition[1];
        vertex.positionZ = pPosition[2];
        vertex.normalX = static_cast<f32>(normal.x);
        vertex.normalY = static_cast<f32>(normal.y);
        vertex.normalZ = static_cast<f32>(normal.z);
        if (corner.t != 0u)
        {
            // .obj puts the texture origin at the bottom left; Vulkan and glTF use the top left.
            const f32 *pTexCoord = obj.texcoords + (static_cast<usize>(corner.t) * 2u);
            vertex.texCoordU = pTexCoord[0];
            vertex.texCoordV = 1.0f - pTexCoord[1];
        }
        pOutMesh->vertices[i] = vertex;
    }
}

static bool hasUsableNormal(const fastObjMesh &obj, u32 normalIndex)
{
    if (normalIndex == 0u)
    {
        return false;
    }

    const f32 *pNormal = obj.normals + (static_cast<usize>(normalIndex) * 3u);
    const bool isFinite = isfinite(pNormal[0]) && isfinite(pNormal[1]) && isfinite(pNormal[2]);
    const bool isNonZero = (pNormal[0] != 0.0f) || (pNormal[1] != 0.0f) || (pNormal[2] != 0.0f);
    return isFinite && isNonZero;
}

static std::vector<Normal> computeSmoothNormals(const fastObjMesh &obj, const std::vector<u32> &positionRemap,
                                                const std::vector<fastObjIndex> &corners)
{
    std::vector<Normal> normals(obj.position_count);
    for (usize i = 0u; i < corners.size(); i += 3u)
    {
        const f32 *pPosition0 = obj.positions + (static_cast<usize>(corners[i].p) * 3u);
        const f32 *pPosition1 = obj.positions + (static_cast<usize>(corners[i + 1u].p) * 3u);
        const f32 *pPosition2 = obj.positions + (static_cast<usize>(corners[i + 2u].p) * 3u);

        f64 edge1[3];
        f64 edge2[3];
        for (u32 axis = 0u; axis < 3u; axis += 1u)
        {
            edge1[axis] = static_cast<f64>(pPosition1[axis]) - static_cast<f64>(pPosition0[axis]);
            edge2[axis] = static_cast<f64>(pPosition2[axis]) - static_cast<f64>(pPosition0[axis]);
        }

        // The cross product length is twice the triangle area, which provides the weighting.
        const f64 crossX = (edge1[1] * edge2[2]) - (edge1[2] * edge2[1]);
        const f64 crossY = (edge1[2] * edge2[0]) - (edge1[0] * edge2[2]);
        const f64 crossZ = (edge1[0] * edge2[1]) - (edge1[1] * edge2[0]);
        for (u32 corner = 0u; corner < 3u; corner += 1u)
        {
            Normal *pNormal = &normals[positionRemap[corners[i + corner].p]];
            pNormal->x += crossX;
            pNormal->y += crossY;
            pNormal->z += crossZ;
        }
    }
    return normals;
}

static Normal normalizeOrUp(const Normal &normal)
{
    const f64 length = sqrt((normal.x * normal.x) + (normal.y * normal.y) + (normal.z * normal.z));
    if (length == 0.0)
    {
        return Normal{ 0.0, 0.0, 1.0 };
    }
    return Normal{ normal.x / length, normal.y / length, normal.z / length };
}

static void weldVertices(IndexedMesh *pMesh)
{
    const usize sourceVertexCount = pMesh->vertices.size();
    std::vector<u32> remap(sourceVertexCount);
    const usize vertexCount = meshopt_generateVertexRemap(remap.data(), pMesh->indices.data(), pMesh->indices.size(),
                                                          pMesh->vertices.data(), sourceVertexCount,
                                                          sizeof(GpuVertex));
    if (vertexCount == sourceVertexCount)
    {
        return;
    }

    meshopt_remapIndexBuffer(pMesh->indices.data(), pMesh->indices.data(), pMesh->indices.size(), remap.data());
    meshopt_remapVertexBuffer(pMesh->vertices.data(), pMesh->vertices.data(), sourceVertexCount, sizeof(GpuVertex),
                              remap.data());
    pMesh->vertices.resize(vertexCount);
}
