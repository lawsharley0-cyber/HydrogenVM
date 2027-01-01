package junit.framework;
public abstract class TestCase extends Assert {
    public TestCase() {}
    public TestCase(String name) {}
    public String getName() { return ""; }
    protected void setUp() throws Exception {}
    protected void tearDown() throws Exception {}
    protected void runTest() throws Throwable {}
    public void runBare() throws Throwable {
        setUp();
        try { runTest(); } finally { tearDown(); }
    }
}
