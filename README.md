# VoxelCraft

![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus&logoColor=white)
![Vulkan 1.0](https://img.shields.io/badge/Vulkan-1.0-AC162C?logo=vulkan&logoColor=white)
![Android 7.0+](https://img.shields.io/badge/Android-7.0%2B%20(arm64)-3DDC84?logo=android&logoColor=white)
![Linux](https://img.shields.io/badge/Linux-X11%20%2F%20XWayland-FCC624?logo=linux&logoColor=black)

Um clone de Minecraft escrito do zero em **C++17 + Vulkan 1.0**, pensado para rodar bem em **GPUs mobile** (Mali, Adreno).

- **Android:** `NativeActivity` pura, sem uma linha de Java/Kotlin.
- **Linux desktop:** versão X11 para iterar rápido no PC, com o mesmo código de jogo e renderização.
- **Zero assets:** texturas são geradas proceduralmente e os shaders SPIR-V são embutidos no binário.

---

## ✨ Funcionalidades

**Marco 1 — núcleo jogável**

- 🌍 **Mundo infinito** em chunks de 16×16×128, gerado por ruído
- 🏞️ **Biomas** definidos por temperatura, umidade e altitude:

  | Bioma | Superfície | Vegetação |
  |---|---|---|
  | Planície | grama | carvalhos esparsos |
  | Floresta | grama | carvalhos densos |
  | Deserto | areia sobre arenito | cactos |
  | Tundra | terra com neve | pinheiros |
  | Montanha | pedra; neve acima da linha de neve | — |
  | Oceano | fundo de areia, coberto de água até o nível do mar | — |

  Encostas íngremes expõem pedra em qualquer bioma (exceto deserto). Costas têm praias de areia (exceto na tundra).
- 🌊 **Água translúcida**: oceanos e lagos no nível do mar (y = 44), fundo escurecendo com a profundidade, névoa azul debaixo d'água
- 🏊 **Natação**: afunda devagar, pulo nada para cima, impulso automático para sair pela margem; quebrar um bloco ao lado da água abre espaço para ela (sem simulação de escoamento)
- 📦 **Streaming de chunks** ao redor do jogador, mais próximos primeiro, gerados e malhados em uma thread própria
- 💾 **Mundo salvo em disco**: blocos alterados, posição, direção do olhar e slot da hotbar voltam ao reabrir o jogo
- 🧱 **Malha otimizada** com face culling e oclusão de ambiente por vértice (AO "estilo Minecraft")
- 🏃 **Física do jogador**: AABB, gravidade, pulo, colisão eixo a eixo e pulo automático em degraus
- 🖥️ **Câmera interpolada**: física fixa em 60 Hz, imagem suave em telas de 90/120 Hz
- ⛏️ **Quebrar e colocar blocos** via raycast DDA, com hotbar de 10 blocos
- 🎨 **Texturas 16×16 procedurais** em um texture array com mipmaps
- 🌫️ **Névoa na distância** e **frustum culling** por chunk
- 📱 **Controles touch**: joystick virtual, arrastar para olhar, botão de pulo

Blocos na hotbar: grama, terra, pedra, pedregulho, tábuas, tronco, folhas, areia, arenito e neve. Também aparecem no mundo: terra com neve, cacto, folhas de pinheiro, água e bedrock (indestrutível).

---

## 🚀 Decisões de performance para GPU mobile

| Decisão | Por quê |
|---|---|
| Vértice de 8 bytes (`R8G8B8A8_UINT` ×2) | Menos banda de memória, que é o gargalo em Mali/Adreno |
| Um index buffer compartilhado por todos os quads | Nenhum índice por chunk; upload de malha só copia vértices |
| Depth `TRANSIENT` + memória `LAZILY_ALLOCATED`, `storeOp = DONT_CARE` | Em GPUs tile-based o depth nunca sai da memória on-chip |
| Pré-rotação do swapchain (`preTransform = currentTransform`) | Evita que o compositor do Android gire cada frame |
| Present mode `FIFO` (vsync) | Sempre disponível, estável e economiza bateria/temperatura |
| Texture array em vez de atlas | Mipmaps sem "vazamento" entre texturas vizinhas |
| Chunks além do fim da névoa não são desenhados | Só somariam pixels da cor do céu |
| Chunks desenhados da frente para trás | O early-Z descarta fragmentos escondidos antes do fragment shader (menos overdraw) |
| AABB de culling com a altura real da malha | Chunks abaixo/acima da câmera são descartados mais cedo |
| Água no fim do mesmo vertex buffer do chunk, desenhada num 2º passe | Sem buffer extra; só a faixa de índices muda. Blend só onde há água, de trás para frente |

---

## 🎮 Controles

| Ação | Android (touch) | Desktop |
|---|---|---|
| Mover | Joystick: nasce onde o dedo toca, nos 40% esquerdos da tela | `W` `A` `S` `D` |
| Olhar | Arrastar no resto da tela | Mouse (clique para capturar, `Esc` libera) |
| Pular / nadar para cima | Botão de pulo | `Espaço` |
| Colocar bloco | Toque curto no resto da tela | Botão direito |
| Quebrar bloco | Segurar parado por 0,4 s; depois repete, mesmo arrastando | Botão esquerdo (um bloco por clique) |
| Trocar bloco | Toque na hotbar | `1`–`9`, `0` ou roda do mouse |
| Sair | Voltar (vai para segundo plano) | Fechar a janela |

Colocar e quebrar agem no bloco sob a **mira**, no centro da tela (alcance de 6 blocos), e não no ponto tocado.

---

## 📲 Gerar o APK

### Opção A — GitHub Actions (sem instalar nada)

O workflow [`.github/workflows/android.yml`](.github/workflows/android.yml) compila um APK release a cada push, em qualquer branch.
Em paralelo, [`.github/workflows/desktop.yml`](.github/workflows/desktop.yml) compila a versão Linux, roda os testes do núcleo (também com ASan/UBSan e TSan) e renderiza 300 frames com a camada de validação do Vulkan (GPU por software), falhando se houver qualquer erro de validação ou se a camada não for encontrada.

1. Faça um fork ou envie o projeto para um repositório seu.
2. Abra **Actions → (última execução) → Artifacts**.
3. Baixe `voxelcraft-apk` no celular e instale.

> O APK release pode ser instalado diretamente (ative "instalar apps de fontes desconhecidas"). Ele é assinado com uma **chave de desenvolvimento versionada** em [`app/debug.keystore`](app/debug.keystore): a assinatura é a mesma na CI e em qualquer PC, e um APK novo atualiza o anterior sem apagar o mundo. A chave é pública, portanto **não serve para publicar em loja**.
>
> ⚠️ Quem tem um APK anterior a essa chave precisa desinstalá-lo uma vez (erro `INSTALL_FAILED_UPDATE_INCOMPATIBLE`). Desinstalar apaga os dados do app, inclusive o mundo salvo.

### Opção B — no PC

**Requisitos:** JDK 17 a 23 (limite do Gradle 8.13) e Android SDK (com `cmdline-tools`). Com as licenças do SDK aceitas, o Gradle baixa o NDK e o CMake automaticamente na primeira vez.

```bash
export ANDROID_HOME=$HOME/Android/Sdk
yes | "$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager" --licenses   # só na primeira vez
./gradlew assembleRelease
adb install -r app/build/outputs/apk/release/app-release.apk
adb logcat -s VoxelCraft      # FPS, pior frame, chunks, posição e bioma a cada 2 s
```

O `versionCode` local é 1; na CI é o número da execução. Para instalar por cima de um APK da CI, passe um valor maior ou igual: `./gradlew assembleRelease -PversionCode=N`.

> ⚠️ Use **release** para medir desempenho: o build debug do código nativo sai sem otimização (`-O0`) e fica bem mais lento.

**Aparelho:** Android 7.0+ (API 24), `arm64-v8a`, com suporte a Vulkan 1.0.

---

## 🐧 Versão desktop (Linux)

**Requisitos:** CMake ≥ 3.22, compilador C++17, headers do Vulkan, `glslc` ou `glslangValidator` e headers da `libxcb` (funciona em X11 ou Wayland via XWayland).

<details>
<summary>Instalando as dependências</summary>

```bash
# Fedora
sudo dnf install cmake ninja-build gcc-c++ vulkan-headers vulkan-loader-devel glslc libxcb-devel

# Ubuntu / Debian (no Ubuntu 22.04, troque glslc por glslang-tools)
sudo apt install cmake ninja-build g++ libvulkan-dev glslc libxcb1-dev
```

Opcional, para `VC_VALIDATION=1`: `vulkan-validation-layers` (Fedora) ou `vulkan-validationlayers` (Ubuntu / Debian).

</details>

```bash
cmake -S . -B build -G Ninja
cmake --build build
./build/voxelcraft
VC_VALIDATION=1 ./build/voxelcraft   # exige a camada de validação do Vulkan; sai com 2 se houver erro
```

**Testes do núcleo** (sem GPU):

```bash
ctest --test-dir build --output-on-failure
./build/core_tests world save        # só algumas áreas

# Com sanitizers: address,undefined ou thread, cada um em seu diretório
cmake -S . -B build-tsan -G Ninja -DVC_SANITIZE=thread
cmake --build build-tsan --target core_tests
ctest --test-dir build-tsan --output-on-failure
```

**Opções de linha de comando:**

| Opção | Descrição |
|---|---|
| `--radius N` | Distância de renderização em chunks, de 2 a 24 (padrão: 8) |
| `--seed N` | Semente do mundo, de 0 a 4294967295 (padrão: 1337). Cada semente tem seu próprio arquivo |
| `--save CAMINHO` | Arquivo do mundo. Se ele já existir, a semente gravada prevalece sobre `--seed` |
| `--no-save` | Não carrega nem salva o mundo |
| `--touch-ui` | Mostra a HUD touch no PC |
| `--spawn X Z` | Começa na terra firme mais próxima de (X, Z) — útil para visitar um bioma (o log mostra o bioma atual) |
| `--look YAW PITCH` | Direção inicial da câmera, em radianos |
| `--frames N` | Encerra após N frames apresentados (testes automatizados); só carrega e salva se houver `--save` |
| `--walk` / `--turn R` | Anda para frente / gira a câmera R rad por frame sozinho |
| `--help` | Mostra a ajuda |

`--spawn` e `--look` só valem para um mundo novo: com um mundo já salvo, combine-os com `--no-save`.

---

## ⚙️ Como funciona

**Frame** (`Game::frame`, em [`src/game/game.cpp`](src/game/game.cpp)): a plataforma traduz a entrada → `beginFrame()` obtém a imagem do swapchain → física em passos fixos de 60 Hz → câmera interpolada → quebrar/colocar → chunks (remalhar editados, inserir prontos, descarregar distantes, pedir os que faltam, enviar até 8 malhas à GPU) → HUD → `endFrame()` desenha e apresenta. Sem swapchain válido o frame é pulado inteiro.

**Chunk**, com raio de renderização R e distância em quadrado:

1. Gerado até R + 1. As edições do jogador são reaplicadas sobre o terreno quando o chunk entra no `World`.
2. Malhado até R, quando os 8 vizinhos já existem: faces e AO da borda dependem deles.
3. Editado: ele e os vizinhos afetados são remalhados no mesmo frame.
4. Descarregado além de R + 2. A folga evita gerar e descartar em sequência quem anda sobre a fronteira.

**Threads:**

| Thread | Dona de |
|---|---|
| Principal (no Android, a do `native_app_glue`) | `World`, jogador, todo o Vulkan e a gravação do save |
| Worker do `ChunkStreamer` | Nada do mundo: recebe coordenadas ou uma cópia dos blocos (`ChunkSnapshot`) e devolve chunks e malhas. Do `World`, só lê o `TerrainGenerator`, que é imutável |

**Surface (Android):** a primeira janela cria o device e o `Game`. Quando a janela some, só a surface e o swapchain são destruídos; o mundo, as malhas e as texturas continuam na memória e servem à janela seguinte. Se o driver perder a surface, ela é recriada na mesma janela. Sem janela ou sem foco o laço dorme até o próximo evento.

**Save:** o jogo grava a cada 30 s se algo mudou, ao ir para segundo plano e ao sair (no desktop, também com `Ctrl+C`, `kill` ou ao fechar o terminal). No desktop, um mundo só abre em uma janela por vez.

- Android: `world.vcs`, no armazenamento interno do app. Desinstalar ou limpar os dados apaga o mundo; não há backup na nuvem.
- Desktop: `$XDG_DATA_HOME/voxelcraft/world-<semente>.vcs`, ou `~/.local/share/voxelcraft/` se a variável não estiver definida.
- A gravação é atômica e guarda a versão anterior em `.bak`, usada se o arquivo principal faltar ou estiver corrompido. Arquivos inválidos são renomeados para `.bad`.
- Formato: binário com semente, versão do gerador, jogador, blocos alterados por chunk e CRC32, descrito no início de [`src/core/save.cpp`](src/core/save.cpp).

### Decisões de arquitetura

| Decisão | Por quê |
|---|---|
| `World` em uma só thread; o worker trabalha com cópias | Ler e alterar blocos dispensa locks, e a geração não trava o frame |
| Um worker, com no máximo 8 gerações e 8 malhas pedidas | Filas curtas dispensam cancelar ou reordenar pedidos quando o jogador muda de direção |
| Malha de edição síncrona, fora da fila | Chunk e vizinhos mudam no mesmo frame, sem fresta na borda |
| Terreno é função pura da semente, inclusive árvores que cruzam chunks | Chunks podem ser gerados em qualquer ordem e em outra thread |
| O save guarda só as edições e a versão do gerador (`kWorldGenVersion`) | Arquivo pequeno. Em troca, mudar o terreno exige incrementar a versão: o save antigo abre com um aviso, e construções podem ficar deslocadas |
| Núcleo compilado com `-ffp-contract=off` | Sem FMA, para a mesma semente gerar o mesmo terreno em x86-64 e arm64 |
| Posições na GPU relativas a uma origem perto da câmera, não ao mundo | Em coordenadas absolutas, `float` perde precisão e a imagem treme longe da origem |
| `core/` sem GPU e `game/` sem plataforma | O núcleo é testado sem janela, e Android e desktop rodam o mesmo jogo |

---

## 🗂️ Estrutura do projeto

```
src/core/      mundo, terreno, streaming, mesher, save, física, texturas, controles touch (sem GPU, testável)
src/render/    renderer Vulkan
src/game/      liga mundo + jogador + renderer, independente de plataforma
src/platform/  android/ (NativeActivity) e desktop/ (X11/xcb)
shaders/       GLSL, compilado para SPIR-V e embutido no binário durante o build
cmake/         scripts de compilação e embutimento dos shaders
tests/         testes do núcleo, um arquivo por área: terrain, world, mesher, streamer, save, player, touch, render_math
app/           módulo Android (Gradle)
```

O mesmo `CMakeLists.txt` é usado nas duas plataformas: no Android ele é chamado pelo Gradle via `externalNativeBuild`.

---

## 🔧 Ajustes rápidos

| O quê | Onde |
|---|---|
| Distância de renderização | `renderRadius` em [`src/game/game.h`](src/game/game.h) (no desktop, também `--radius`) |
| Malhas enviadas à GPU por frame | `uploadsPerFrame` em [`src/game/game.h`](src/game/game.h) |
| Gerações e malhas pedidas ao worker | `kMaxGenInFlight` e `kMaxMeshInFlight` em [`src/core/chunk_streamer.h`](src/core/chunk_streamer.h) |
| Intervalo do salvamento automático | `kAutosaveSeconds` em [`src/game/game.cpp`](src/game/game.cpp) |
| Imagem girada em algum aparelho | `kUsePreRotation = false` em [`src/render/swapchain.cpp`](src/render/swapchain.cpp) |
| Sensibilidade do toque | `kLookSensitivity` em [`src/core/touch_controls.cpp`](src/core/touch_controls.cpp) |
| Blocos da hotbar | `kHotbar` em [`src/core/block.h`](src/core/block.h) (os saves guardam o valor de `Block`: não renumere blocos) |
| Limiares/densidade dos biomas | `biomeAt` e `placeVegetation` em [`src/core/terrain.cpp`](src/core/terrain.cpp); incremente `kWorldGenVersion` em [`src/core/terrain.h`](src/core/terrain.h) |

---

## 📝 Aviso

Projeto de estudo, sem relação com a Mojang ou a Microsoft. "Minecraft" é marca registrada de seus respectivos donos.
