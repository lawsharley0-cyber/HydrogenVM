# Android launcher walk

From android run `gradle :app:testDebugUnitTest --tests com.hydrogenvm.android.HomeTest`. Run HomeTest as a Robolectric 4.14.1 JUnit 4 test with native graphics on Java 17, API 34.
Include the Android application's Java sources and generated R class. The test launches the
actual MainActivity with an empty library. It requires no native engine or guest files.
The test writes normal.png, wide.png, drawer.png, recent.png and no-clock.png in the JVM temporary
directory. Inspect icon labels, clock alignment and dock visibility at both resolutions.
No intents to other applications are sent.
