// Malha do chunk: geometria, oclusão, culling (inclusive na borda entre chunks) e água.
#include <memory>
#include <vector>

#include "core/mesher.h"
#include "core/terrain.h"
#include "core/world.h"
#include "test_util.h"

namespace {

// Chunk malhado em todos os testes: coordenadas negativas e diferentes entre si.
constexpr int kCx = -3, kCz = 2, kOx = kCx * CHUNK_SIZE, kOz = kCz * CHUNK_SIZE;
constexpr int kNormal[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};

// Vizinhança 3x3 de (kCx, kCz) e de (kCx + 1, kCz), preenchida por blockAt(x, y, z) em coordenadas de mundo.
template <class F>
void fillArea(World& w, F blockAt) {
    for (int cz = kCz - 1; cz <= kCz + 1; ++cz)
        for (int cx = kCx - 1; cx <= kCx + 2; ++cx) {
            auto c = std::make_unique<Chunk>();
            c->cx = cx;
            c->cz = cz;
            for (int y = 0; y < CHUNK_HEIGHT; ++y)
                for (int z = 0; z < CHUNK_SIZE; ++z)
                    for (int x = 0; x < CHUNK_SIZE; ++x)
                        c->set(x, y, z, blockAt(cx * CHUNK_SIZE + x, y, cz * CHUNK_SIZE + z));
            w.insertChunk(std::move(c));
        }
}
void fillAir(World& w) {
    fillArea(w, [](int, int, int) { return BLOCK_AIR; });
}

ChunkMesh meshAt(const World& w, int cx = kCx, int cz = kCz) { return buildChunkMesh(snapshotChunk(w, cx, cz)); }

int faceOf(const ChunkVertex& v) { return v.faceAo & 7; }
int aoOf(const ChunkVertex& v) { return v.faceAo >> 3; }

int countFaces(const ChunkMesh& m, int face, int layer) {
    int n = 0;
    for (size_t i = 0; i < m.verts.size(); i += 4) n += faceOf(m.verts[i]) == face && m.verts[i].layer == layer;
    return n;
}

// Confere a malha inteira contra as regras aplicadas célula a célula, sem usar as tabelas do mesher.
void checkMesh(const World& w, const ChunkMesh& m) {
    auto at = [&](const int c[3]) -> uint8_t {
        return c[1] < 0 ? static_cast<uint8_t>(BLOCK_BEDROCK) : w.getBlock(kOx + c[0], c[1], kOz + c[2]);
    };
    auto visible = [&](const int c[3], int face) {
        const uint8_t b = at(c);
        int opaque = 0;
        for (const auto& n : kNormal) {
            const int q[3] = {c[0] + n[0], c[1] + n[1], c[2] + n[2]};
            opaque += blockOpaque(at(q));
        }
        if (b == BLOCK_AIR || opaque == 6) return false;
        const int q[3] = {c[0] + kNormal[face][0], c[1] + kNormal[face][1], c[2] + kNormal[face][2]};
        if (b != BLOCK_WATER) return !blockOpaque(at(q));
        return at(q) == BLOCK_AIR || (face == 2 && c[1] == SEA_LEVEL && at(q) != BLOCK_WATER);
    };

    bool sameFace = true, winding = true, uvs = true, tiles = true, ao = true, diagonal = true, flags = true;
    bool waterLast = true, onlyVisible = true, unique = true;
    std::vector<bool> seen(CHUNK_VOLUME * 6);
    for (size_t i = 0; i < m.verts.size(); i += 4) {
        const ChunkVertex* v = &m.verts[i];
        const int face = faceOf(v[0]);
        const int* n = kNormal[face];
        int p[4][3], lo[3] = {255, 255, 255};
        for (int k = 0; k < 4; ++k) {
            sameFace &= faceOf(v[k]) == face && v[k].layer == v[0].layer;
            p[k][0] = v[k].x; p[k][1] = v[k].y; p[k][2] = v[k].z;
            for (int a = 0; a < 3; ++a) lo[a] = p[k][a] < lo[a] ? p[k][a] : lo[a];
        }
        // Os dois triângulos do índice compartilhado são metades de um quadrado 1x1 virado para n.
        for (int t = 1; t <= 2; ++t)
            for (int a = 0; a < 3; ++a) {
                const int b = (a + 1) % 3, c = (a + 2) % 3;
                winding &= (p[t][b] - p[0][b]) * (p[t + 1][c] - p[0][c]) -
                               (p[t][c] - p[0][c]) * (p[t + 1][b] - p[0][b]) == n[a];
            }
        // Bloco dono da face: nas faces positivas ele fica atrás do plano.
        const int cell[3] = {lo[0] - (n[0] > 0), lo[1] - (n[1] > 0), lo[2] - (n[2] > 0)};
        const int front[3] = {cell[0] + n[0], cell[1] + n[1], cell[2] + n[2]};
        const bool inChunk = cell[0] >= 0 && cell[0] < CHUNK_SIZE && cell[1] >= 0 && cell[1] < CHUNK_HEIGHT &&
                             cell[2] >= 0 && cell[2] < CHUNK_SIZE;
        onlyVisible &= inChunk && visible(cell, face);
        if (!inChunk) continue;
        const size_t id = static_cast<size_t>(Chunk::index(cell[0], cell[1], cell[2])) * 6 + face;
        unique &= !seen[id];
        seen[id] = true;

        const uint8_t block = at(cell);
        const bool water = block == BLOCK_WATER;
        tiles &= v[0].layer == blockTile(block, face);
        waterLast &= water == (i / 4 >= m.opaqueQuads);
        const int up[3] = {cell[0], cell[1] + 1, cell[2]};
        const bool surface = water && visible(cell, 2) && at(up) != BLOCK_WATER;
        for (int k = 0; k < 4; ++k) {
            const int d[3] = {p[k][0] - cell[0], p[k][1] - cell[1], p[k][2] - cell[2]};  // canto, 0 ou 1
            // Laterais: v=0 no alto e u cresce para a direita de quem olha; topo e base seguem x, z.
            const int right = n[0] ? (n[0] > 0 ? 1 - d[2] : d[2]) : (n[2] > 0 ? d[0] : 1 - d[0]);
            uvs &= n[1] ? (v[k].u == d[0] && v[k].v == d[2]) : (v[k].u == right && v[k].v == 1 - d[1]);
            flags &= v[k].flags == ((surface && d[1] ? 1 : 0) | (!water && at(front) == BLOCK_WATER ? 2 : 0));
            // AO: os outros 3 blocos que tocam o canto no plano em frente à face.
            int side[2], sides = 0, diag[3] = {front[0], front[1], front[2]};
            for (int a = 0; a < 3; ++a) {
                if (n[a]) continue;
                int s[3] = {front[0], front[1], front[2]};
                s[a] += d[a] ? 1 : -1;
                diag[a] = s[a];
                side[sides++] = blockOpaque(at(s));
            }
            const int open = side[0] && side[1] ? 0 : 3 - side[0] - side[1] - blockOpaque(at(diag));
            ao &= aoOf(v[k]) == (water ? 3 : open);
        }
        diagonal &= aoOf(v[0]) + aoOf(v[2]) >= aoOf(v[1]) + aoOf(v[3]);
    }
    size_t expected = 0;
    for (int y = 0; y < CHUNK_HEIGHT; ++y)
        for (int z = 0; z < CHUNK_SIZE; ++z)
            for (int x = 0; x < CHUNK_SIZE; ++x) {
                const int c[3] = {x, y, z};
                if (at(c) == BLOCK_AIR) continue;
                for (int f = 0; f < 6; ++f) expected += visible(c, f);
            }
    CHECK(m.verts.size() == expected * 4);
    CHECK(onlyVisible);
    CHECK(unique);
    CHECK(sameFace);
    CHECK(winding);
    CHECK(uvs);
    CHECK(tiles);
    CHECK(ao);
    CHECK(diagonal);
    CHECK(flags);
    CHECK(waterLast);
}

// Um bloco só, com os valores esperados escritos à mão.
void testLoneBlock() {
    World w(1);
    fillAir(w);
    w.setBlock(kOx + 3, 70, kOz + 11, BLOCK_GRASS);
    const ChunkMesh m = meshAt(w);
    CHECK(m.verts.size() == 24 && m.opaqueQuads == 6);
    checkMesh(w, m);
    // Soma dos 4 vértices (4x o centro da face) e textura de cada face.
    const int expected[6][4] = {{16, 282, 46, TILE_GRASS_SIDE}, {12, 282, 46, TILE_GRASS_SIDE},
                                {14, 284, 46, TILE_GRASS_TOP},  {14, 280, 46, TILE_DIRT},
                                {14, 282, 48, TILE_GRASS_SIDE}, {14, 282, 44, TILE_GRASS_SIDE}};
    int faces = 0;
    for (size_t i = 0; i < m.verts.size(); i += 4) {
        int sum[3] = {0, 0, 0};
        for (int k = 0; k < 4; ++k) {
            sum[0] += m.verts[i + k].x;
            sum[1] += m.verts[i + k].y;
            sum[2] += m.verts[i + k].z;
            CHECK(aoOf(m.verts[i + k]) == 3 && m.verts[i + k].flags == 0);
        }
        const int* e = expected[faceOf(m.verts[i])];
        CHECK(sum[0] == e[0] && sum[1] == e[1] && sum[2] == e[2] && m.verts[i].layer == e[3]);
        faces |= 1 << faceOf(m.verts[i]);
    }
    CHECK(faces == 63);
}

// AO máximo no canto fechado por dois blocos; um terceiro só na diagonal tira 1 nível.
void testAmbientOcclusion() {
    World w(1);
    fillAir(w);
    const int x = kOx + 5, z = kOz + 9;
    w.setBlock(x, 60, z, BLOCK_STONE);
    w.setBlock(x + 1, 61, z, BLOCK_PLANKS);
    w.setBlock(x, 61, z + 1, BLOCK_PLANKS);
    w.setBlock(x - 1, 61, z - 1, BLOCK_PLANKS);
    const ChunkMesh m = meshAt(w);
    checkMesh(w, m);
    int corners = 0;
    for (const ChunkVertex& v : m.verts) {
        if (v.layer != TILE_STONE || faceOf(v) != 2) continue;
        ++corners;
        const int dx = v.x - 5, dz = v.z - 9;
        CHECK(aoOf(v) == (dx && dz ? 0 : 2));  // lateral em (1,0) e (0,1), diagonal em (0,0)
    }
    CHECK(corners == 4);
}

// Faces e AO na borda dependem do chunk vizinho, inclusive o da diagonal.
void testChunkBorder() {
    World w(1);
    fillAir(w);
    w.setBlock(kOx + 15, 64, kOz + 4, BLOCK_STONE);
    w.setBlock(kOx + 16, 64, kOz + 4, BLOCK_DIRT);  // chunk (kCx+1, kCz)
    ChunkMesh m = meshAt(w);
    CHECK(countFaces(m, 0, TILE_STONE) == 0);
    CHECK(m.verts.size() == 20);  // nenhum quad do bloco do vizinho
    checkMesh(w, m);
    m = meshAt(w, kCx + 1);
    CHECK(countFaces(m, 1, TILE_DIRT) == 0);
    CHECK(m.verts.size() == 20);

    // Bloco no canto: o AO do vértice (16, 16) vem só do chunk da diagonal.
    w.setBlock(kOx + 15, 80, kOz + 15, BLOCK_COBBLE);
    w.setBlock(kOx + 16, 81, kOz + 16, BLOCK_SAND);
    m = meshAt(w);
    checkMesh(w, m);
    for (const ChunkVertex& v : m.verts)
        if (v.layer == TILE_COBBLE && faceOf(v) == 2) CHECK(aoOf(v) == (v.x == 16 && v.z == 16 ? 2 : 3));
}

// O fundo do mundo não tem face de baixo; o teto tem a de cima.
void testVerticalLimits() {
    World w(1);
    fillAir(w);
    w.setBlock(kOx + 2, 1, kOz + 13, BLOCK_STONE);
    w.setBlock(kOx + 2, CHUNK_HEIGHT - 1, kOz + 13, BLOCK_LOG);
    w.getChunk(kCx, kCz)->set(7, 0, 1, BLOCK_BEDROCK);
    const ChunkMesh m = meshAt(w);
    CHECK(countFaces(m, 3, TILE_BEDROCK) == 0 && countFaces(m, 2, TILE_BEDROCK) == 1);
    CHECK(countFaces(m, 3, TILE_STONE) == 1);
    CHECK(countFaces(m, 2, TILE_LOG_TOP) == 1);
    checkMesh(w, m);
}

// Mar sobre areia: a superfície continua inteira com uma plataforma por cima.
void testWater() {
    World w(1);
    fillArea(w, [](int, int y, int) { return y <= 40 ? BLOCK_SAND : (y <= SEA_LEVEL ? BLOCK_WATER : BLOCK_AIR); });
    ChunkMesh m = meshAt(w);
    CHECK(m.opaqueQuads == 256 && m.verts.size() == 512 * 4);
    for (size_t i = 0; i < m.verts.size(); ++i) {
        const ChunkVertex& v = m.verts[i];
        const bool water = i >= 256 * 4;
        CHECK(faceOf(v) == 2 && v.layer == (water ? TILE_WATER : TILE_SAND));
        CHECK(v.y == (water ? SEA_LEVEL + 1 : 41) && v.flags == (water ? 1 : 2));
    }
    checkMesh(w, m);

    for (int dz = 0; dz < 5; ++dz)
        for (int dx = 0; dx < 5; ++dx) w.setBlock(kOx + 9 + dx, SEA_LEVEL + 1, kOz + 2 + dz, BLOCK_PLANKS);
    m = meshAt(w);
    CHECK(countFaces(m, 2, TILE_WATER) == 256);
    CHECK(countFaces(m, 3, TILE_PLANKS) == 25);
    checkMesh(w, m);

    // Bloco submerso não cria superfície na água de baixo dele.
    w.setBlock(kOx + 4, 43, kOz + 12, BLOCK_COBBLE);
    m = meshAt(w);
    CHECK(countFaces(m, 2, TILE_WATER) == 256);
    CHECK(m.verts.size() / 4 - m.opaqueQuads == 256);
    checkMesh(w, m);
}

// Água presa sob um teto, com o lado aberto para o ar, encosta no teto: nada a rebaixar.
void testCoveredWaterSide() {
    World w(1);
    fillAir(w);
    w.setBlock(kOx + 6, 20, kOz + 10, BLOCK_WATER);
    w.setBlock(kOx + 6, 21, kOz + 10, BLOCK_STONE);
    const ChunkMesh m = meshAt(w);
    CHECK(countFaces(m, 2, TILE_WATER) == 0 && countFaces(m, 0, TILE_WATER) == 1);
    for (const ChunkVertex& v : m.verts) CHECK((v.flags & 1) == 0);
    checkMesh(w, m);
}

// Mistura de todos os blocos, do fundo maciço ao topo esparso: cobre as combinações de vizinhança.
void testRandomVolume() {
    World w(1);
    uint32_t state = 2463534242u;
    fillArea(w, [&](int, int y, int) -> uint8_t {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        const uint32_t r = state >> 8;
        if (static_cast<int>(r % 128) < y) return r / 128 % 4 ? BLOCK_AIR : BLOCK_WATER;
        return static_cast<uint8_t>(1 + r / 128 % (BLOCK_COUNT - 1));
    });
    const ChunkMesh m = meshAt(w);
    CHECK(m.opaqueQuads > 10000 && m.verts.size() / 4 - m.opaqueQuads > 1000);
    checkMesh(w, m);
}

// A malha sai só do snapshot: edições posteriores no mundo não entram.
void testSnapshotIsIndependent() {
    World w(1);
    fillAir(w);
    w.setBlock(kOx + 1, 50, kOz + 6, BLOCK_SNOW);
    const ChunkSnapshot snap = snapshotChunk(w, kCx, kCz);
    w.setBlock(kOx + 2, 50, kOz + 6, BLOCK_SNOW);
    CHECK(buildChunkMesh(snap).verts.size() == 24);
    CHECK(meshAt(w).verts.size() == 40);
}

}  // namespace

void runMesherTests() {
    testLoneBlock();
    testAmbientOcclusion();
    testChunkBorder();
    testVerticalLimits();
    testWater();
    testCoveredWaterSide();
    testRandomVolume();
    testSnapshotIsIndependent();
}
