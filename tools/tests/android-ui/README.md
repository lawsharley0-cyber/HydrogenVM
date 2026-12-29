# Android launcher walk

From android run `gradle :app:testDebugUnitTest --tests com.hydrogenvm.android.HomeTest`. Run HomeTest as a Robolectric 4.14.1 JUnit 4 test with native graphics on Java 17, API 34.
Include the Android application's Java sources and generated R class. The test launches the
actual MainActivity with empty and synthetic libraries. It requires no native engine or guest files.
The test writes normal.png, wide.png, drawer.png, recent.png and no-clock.png in the JVM temporary
directory. Inspect icon labels, clock alignment and dock visibility at both resolutions.
The populated walk saves games.png, all-games.png, played.png, home-settings.png
and ring.png. The personalization test imports generated PNGs, checks the
thumbnail and alpha, submits a broken replacement and verifies the previous
icon survives. It writes prior.png, personal.png and settings-new.png.
No intents to other applications are sent.
