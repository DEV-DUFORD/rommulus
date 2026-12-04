pluginManagement {
    repositories {
        google()
        // On GitHub Actions, Maven Central frequently rate-limits shared Azure egress IPs
        // with HTTP 429 when parallel jobs cold-resolve artifacts. Prefer Google's GCS
        // Maven Central mirror on CI and fall back to mavenCentral() for any uncached POMs.
        if (System.getenv("CI").equals("true", ignoreCase = true)) {
            maven(url = "https://maven-central.storage-download.googleapis.com/maven2/")
        }
        mavenCentral()
        gradlePluginPortal()
    }
}

dependencyResolutionManagement {
    repositoriesMode.set(RepositoriesMode.FAIL_ON_PROJECT_REPOS)
    repositories {
        google()
        if (System.getenv("CI").equals("true", ignoreCase = true)) {
            maven(url = "https://maven-central.storage-download.googleapis.com/maven2/")
        }
        mavenCentral()
    }
}

rootProject.name = "romm-android-tv"
include(":app")
include(":shared:domain")
include(":shared:network")
include(":shared:storage-api")
include(":shared:presentation")
include(":shared:ui")
include(":desktop")
