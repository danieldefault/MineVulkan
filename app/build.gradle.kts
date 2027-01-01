plugins {
    id("com.android.application")
}

// O Android só atualiza para um versionCode igual ou maior: na CI ele cresce com o número da execução.
// Localmente: ./gradlew assembleRelease -PversionCode=N
val buildNumber = providers.gradleProperty("versionCode")
    .orElse(providers.environmentVariable("GITHUB_RUN_NUMBER"))
    .getOrElse("1")
    .toInt()

android {
    namespace = "com.daniel.voxelcraft"
    compileSdk = 35
    ndkVersion = "27.0.12077973"

    defaultConfig {
        applicationId = "com.daniel.voxelcraft"
        minSdk = 24        // Vulkan 1.0 está disponível a partir do Android 7.0
        targetSdk = 35
        versionCode = buildNumber
        versionName = "0.1"
        ndk {
            abiFilters += listOf("arm64-v8a")
        }
        externalNativeBuild {
            cmake {
                arguments += listOf(
                    "-DANDROID_STL=c++_static",
                    "-DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON"  // aparelhos com páginas de 16 KB
                )
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("../CMakeLists.txt")
        }
    }

    signingConfigs {
        // Chave de desenvolvimento, versionada de propósito: sem segredo nem valor (alias androiddebugkey,
        // senha padrão "android"). Mantém a mesma assinatura em toda máquina e na CI; se ela mudasse, atualizar
        // exigiria desinstalar o app, o que apaga o mundo salvo. Não serve para publicar em loja.
        getByName("debug") {
            storeFile = file("debug.keystore")
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            // Mesma chave do debug, para poder instalar direto no aparelho.
            signingConfig = signingConfigs.getByName("debug")
        }
    }
}
