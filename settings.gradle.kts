pluginManagement {
    repositories { google(); mavenCentral(); gradlePluginPortal() }
}
dependencyResolutionManagement {
    repositoriesMode.set(RepositoriesMode.FAIL_ON_PROJECT_REPOS)
    repositories {
        google(); mavenCentral()
        // usb-serial-for-android (MIT): USB ELM327 / vLinker adapters (CH340, FTDI, CP210x, PL2303). Only that group from JitPack.
        maven("https://jitpack.io") { content { includeGroup("com.github.mik3y") } }
    }
}
rootProject.name = "OPIS"
include(":app")
