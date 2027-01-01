#include "mesher.h"

#include <algorithm>

#include "terrain.h"
#include "world.h"

namespace {

// Passo no volume do snapshot ao andar 1 bloco em x, y e z.
constexpr int kStep[3] = {1, ChunkSnapshot::PX * ChunkSnapshot::PZ, ChunkSnapshot::PX};

// Índice = face (0:+X 1:-X 2:+Y 3:-Y 4:+Z 5:-Z).
struct FaceDef {
    int c[4][3];
    uint8_t uv[4][2];
};

// Cantos em ordem anti-horária vista de fora (normal = (p1-p0) x (p2-p0)).
constexpr FaceDef kFaces[6] = {
    {{{1, 0, 0}, {1, 1, 0}, {1, 1, 1}, {1, 0, 1}}, {{1, 1}, {1, 0}, {0, 0}, {0, 1}}},
    {{{0, 0, 1}, {0, 1, 1}, {0, 1, 0}, {0, 0, 0}}, {{1, 1}, {1, 0}, {0, 0}, {0, 1}}},
    {{{0, 1, 0}, {0, 1, 1}, {1, 1, 1}, {1, 1, 0}}, {{0, 0}, {0, 1}, {1, 1}, {1, 0}}},
    {{{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}}, {{0, 0}, {1, 0}, {1, 1}, {0, 1}}},
    {{{1, 0, 1}, {1, 1, 1}, {0, 1, 1}, {0, 0, 1}}, {{1, 1}, {1, 0}, {0, 0}, {0, 1}}},
    {{{0, 0, 0}, {0, 1, 0}, {1, 1, 0}, {1, 0, 0}}, {{1, 1}, {1, 0}, {0, 0}, {0, 1}}},
};

bool buried(const uint8_t* p) {
    return blockOpaque(p[kStep[0]]) && blockOpaque(p[-kStep[0]]) && blockOpaque(p[kStep[1]]) &&
           blockOpaque(p[-kStep[1]]) && blockOpaque(p[kStep[2]]) && blockOpaque(p[-kStep[2]]);
}

}  // namespace

ChunkSnapshot snapshotChunk(const World& world, int cx, int cz) {
    ChunkSnapshot snap;
    snap.blocks.assign(static_cast<size_t>(ChunkSnapshot::PX) * ChunkSnapshot::PY * ChunkSnapshot::PZ, BLOCK_AIR);
    // Abaixo de y=0 é sólido: não desenha a face de baixo do bedrock.
    std::fill_n(snap.blocks.begin(), kStep[1], static_cast<uint8_t>(BLOCK_BEDROCK));

    for (int dz = -1; dz <= 1; ++dz) {
        for (int dx = -1; dx <= 1; ++dx) {
            const Chunk& c = *world.getChunk(cx + dx, cz + dz);
            const int x0 = dx < 0 ? CHUNK_SIZE - 1 : 0, x1 = dx > 0 ? 1 : CHUNK_SIZE;
            const int z0 = dz < 0 ? CHUNK_SIZE - 1 : 0, z1 = dz > 0 ? 1 : CHUNK_SIZE;
            for (int y = 0; y < CHUNK_HEIGHT; ++y)
                for (int z = z0; z < z1; ++z)
                    std::copy_n(c.blocks + Chunk::index(x0, y, z), x1 - x0,
                                snap.blocks.data() +
                                    ChunkSnapshot::index(x0 + dx * CHUNK_SIZE, y, z + dz * CHUNK_SIZE));
        }
    }
    return snap;
}

ChunkMesh buildChunkMesh(const ChunkSnapshot& snap) {
    ChunkMesh mesh;
    std::vector<ChunkVertex> water;

    for (int y = 0; y < CHUNK_HEIGHT; ++y) {
        for (int z = 0; z < CHUNK_SIZE; ++z) {
            for (int x = 0; x < CHUNK_SIZE; ++x) {
                const uint8_t* p = snap.blocks.data() + ChunkSnapshot::index(x, y, z);
                const uint8_t b = *p;
                if (b == BLOCK_AIR || buried(p)) continue;  // a maioria dos blocos é enterrada
                const bool isWater = b == BLOCK_WATER;
                // A superfície é rebaixada, então no nível do mar ela aparece na fresta sob um bloco
                // apoiado na água. Mais fundo, a água coberta vai até o teto e não tem superfície.
                const uint8_t above = p[kStep[1]];
                const bool waterTop = isWater && above != BLOCK_WATER && (!blockOpaque(above) || y == SEA_LEVEL);
                for (int f = 0; f < 6; ++f) {
                    const int axis = f / 2;
                    const uint8_t* q = p + (f % 2 ? -kStep[axis] : kStep[axis]);  // bloco em frente à face
                    if (blockOpaque(*q) && !(waterTop && f == 2)) continue;
                    const bool facesWater = *q == BLOCK_WATER;
                    if (isWater && facesWater) continue;

                    const FaceDef& fd = kFaces[f];
                    const int t1 = (axis + 1) % 3, t2 = (axis + 2) % 3;
                    int ao[4];
                    ChunkVertex v[4];
                    for (int k = 0; k < 4; ++k) {
                        const int* c = fd.c[k];
                        ao[k] = 3;
                        if (!isWater) {  // água não recebe oclusão
                            const int d1 = c[t1] ? kStep[t1] : -kStep[t1], d2 = c[t2] ? kStep[t2] : -kStep[t2];
                            const int s1 = blockOpaque(q[d1]), s2 = blockOpaque(q[d2]);
                            ao[k] = (s1 && s2) ? 0 : 3 - (s1 + s2 + blockOpaque(q[d1 + d2]));
                        }
                        v[k].x = static_cast<uint8_t>(x + c[0]);
                        v[k].y = static_cast<uint8_t>(y + c[1]);
                        v[k].z = static_cast<uint8_t>(z + c[2]);
                        v[k].faceAo = static_cast<uint8_t>(f | (ao[k] << 3));
                        v[k].layer = blockTile(b, f);
                        v[k].u = fd.uv[k][0];
                        v[k].v = fd.uv[k][1];
                        v[k].flags = static_cast<uint8_t>(((waterTop && c[1]) ? 1 : 0) |
                                                          ((!isWater && facesWater) ? 2 : 0));
                    }
                    // Troca a diagonal do quad para AO sem anisotropia.
                    if (ao[0] + ao[2] < ao[1] + ao[3]) std::rotate(v, v + 1, v + 4);
                    std::vector<ChunkVertex>& dst = isWater ? water : mesh.verts;
                    dst.insert(dst.end(), v, v + 4);
                }
            }
        }
    }
    mesh.opaqueQuads = static_cast<uint32_t>(mesh.verts.size() / 4);
    mesh.verts.insert(mesh.verts.end(), water.begin(), water.end());
    return mesh;
}
