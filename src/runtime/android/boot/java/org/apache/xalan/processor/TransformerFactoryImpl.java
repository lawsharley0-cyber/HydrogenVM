// HydrogenVM's own, under the name that javax.xml.transform asks for. Android has all of Xalan here; this one writes a
// document as it is (what apps use it for: saving XML) and says so when it is given a style sheet.
package org.apache.xalan.processor;

import java.io.BufferedWriter;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.io.OutputStreamWriter;
import java.io.Writer;
import java.net.URI;
import java.nio.charset.Charset;
import java.nio.charset.CharsetEncoder;
import java.util.HashMap;
import java.util.Properties;
import javax.xml.parsers.DocumentBuilder;
import javax.xml.parsers.DocumentBuilderFactory;
import javax.xml.parsers.ParserConfigurationException;
import javax.xml.transform.ErrorListener;
import javax.xml.transform.OutputKeys;
import javax.xml.transform.Result;
import javax.xml.transform.Source;
import javax.xml.transform.Templates;
import javax.xml.transform.Transformer;
import javax.xml.transform.TransformerConfigurationException;
import javax.xml.transform.TransformerException;
import javax.xml.transform.TransformerFactory;
import javax.xml.transform.URIResolver;
import javax.xml.transform.dom.DOMResult;
import javax.xml.transform.dom.DOMSource;
import javax.xml.transform.sax.SAXSource;
import javax.xml.transform.stream.StreamResult;
import javax.xml.transform.stream.StreamSource;
import org.w3c.dom.Document;
import org.w3c.dom.DocumentType;
import org.w3c.dom.NamedNodeMap;
import org.w3c.dom.Node;
import org.xml.sax.InputSource;
import org.xml.sax.SAXException;

public class TransformerFactoryImpl extends TransformerFactory {
    private static final ErrorListener THROWS = new ErrorListener() {
        public void warning(TransformerException e) {}
        public void error(TransformerException e) throws TransformerException { throw e; }
        public void fatalError(TransformerException e) throws TransformerException { throw e; }
    };
    private URIResolver resolver;
    private ErrorListener listener = THROWS;
    private final HashMap<String, Object> attributes = new HashMap<String, Object>();

    @Override public Transformer newTransformer() { return new Same(listener, resolver); }
    @Override public Transformer newTransformer(Source style) throws TransformerConfigurationException { throw new TransformerConfigurationException("HydrogenVM has no style sheets"); }
    @Override public Templates newTemplates(Source style) throws TransformerConfigurationException { throw new TransformerConfigurationException("HydrogenVM has no style sheets"); }
    @Override public Source getAssociatedStylesheet(Source of, String media, String title, String charset) throws TransformerConfigurationException { throw new TransformerConfigurationException("HydrogenVM has no style sheets"); }
    @Override public void setURIResolver(URIResolver one) { resolver = one; }
    @Override public URIResolver getURIResolver() { return resolver; }
    @Override public void setFeature(String name, boolean value) throws TransformerConfigurationException {
        if (name == null) throw new NullPointerException("name == null");
        if (value) throw new TransformerConfigurationException("Unsupported feature: " + name);
    }
    @Override public boolean getFeature(String name) {
        if (name == null) throw new NullPointerException("name == null");
        return name.equals(DOMSource.FEATURE) || name.equals(DOMResult.FEATURE) || name.equals(StreamSource.FEATURE) || name.equals(StreamResult.FEATURE) || name.equals(SAXSource.FEATURE);
    }
    @Override public void setAttribute(String name, Object value) { if (!name.equals("indent-number") && !name.endsWith("indent-amount")) throw new IllegalArgumentException(name); attributes.put(name, value); }
    @Override public Object getAttribute(String name) { if (!attributes.containsKey(name)) throw new IllegalArgumentException(name); return attributes.get(name); }
    @Override public void setErrorListener(ErrorListener one) { if (one == null) throw new IllegalArgumentException("listener == null"); listener = one; }
    @Override public ErrorListener getErrorListener() { return listener; }

    private static final class Same extends Transformer {
        private static final String INDENT_AMOUNT = "{http://xml.apache.org/xslt}indent-amount";
        private Properties output = new Properties();
        private final HashMap<String, Object> parameters = new HashMap<String, Object>();
        private ErrorListener listener;
        private URIResolver resolver;
        private Writer out;
        private CharsetEncoder encoder;   // null: every character can be written
        private int step;                 // how far in each level is, or -1

        Same(ErrorListener listener, URIResolver resolver) {
            this.listener = listener;
            this.resolver = resolver;
        }
        @Override public void setParameter(String name, Object value) { parameters.put(name, value); }
        @Override public Object getParameter(String name) { return parameters.get(name); }
        @Override public void clearParameters() { parameters.clear(); }
        @Override public void setURIResolver(URIResolver one) { resolver = one; }
        @Override public URIResolver getURIResolver() { return resolver; }
        @Override public void setErrorListener(ErrorListener one) { if (one == null) throw new IllegalArgumentException("listener == null"); listener = one; }
        @Override public ErrorListener getErrorListener() { return listener; }
        @Override public void setOutputProperties(Properties all) {
            output = new Properties();
            if (all != null) for (java.util.Enumeration<?> names = all.propertyNames(); names.hasMoreElements(); ) {
                final String name = (String) names.nextElement();
                setOutputProperty(name, all.getProperty(name));
            }
        }
        @Override public Properties getOutputProperties() {
            final Properties all = new Properties();
            for (String name : KNOWN) if (getOutputProperty(name) != null) all.setProperty(name, getOutputProperty(name));
            all.putAll(output);
            return all;
        }
        private static final String[] KNOWN = {OutputKeys.METHOD, OutputKeys.VERSION, OutputKeys.ENCODING, OutputKeys.OMIT_XML_DECLARATION, OutputKeys.STANDALONE, OutputKeys.DOCTYPE_PUBLIC,
            OutputKeys.DOCTYPE_SYSTEM, OutputKeys.CDATA_SECTION_ELEMENTS, OutputKeys.INDENT, OutputKeys.MEDIA_TYPE};
        private static void check(String name) {
            if (name.startsWith("{")) return;
            for (String one : KNOWN) if (one.equals(name)) return;
            throw new IllegalArgumentException("Output property not recognized: " + name);
        }
        @Override public void setOutputProperty(String name, String value) {
            check(name);
            if (value == null) output.remove(name);
            else output.setProperty(name, value);
        }
        @Override public String getOutputProperty(String name) {
            check(name);
            final String set = output.getProperty(name);
            if (set != null) return set;
            if (name.equals(OutputKeys.METHOD)) return "xml";
            if (name.equals(OutputKeys.VERSION)) return "1.0";
            if (name.equals(OutputKeys.ENCODING)) return "UTF-8";
            if (name.equals(OutputKeys.MEDIA_TYPE)) return "text/xml";
            return name.equals(OutputKeys.OMIT_XML_DECLARATION) || name.equals(OutputKeys.INDENT) ? "no" : null;
        }

        private static Document document(InputSource in) throws TransformerException {
            try {
                final DocumentBuilderFactory factory = DocumentBuilderFactory.newInstance();
                factory.setNamespaceAware(true);
                final DocumentBuilder builder = factory.newDocumentBuilder();
                return in == null ? builder.newDocument() : builder.parse(in);
            } catch (ParserConfigurationException e) {
                throw new TransformerException(e);
            } catch (SAXException e) {
                throw new TransformerException(e);
            } catch (IOException e) {
                throw new TransformerException(e);
            }
        }

        @Override public void transform(Source source, Result result) throws TransformerException {
            final Node from;
            if (source instanceof DOMSource) {
                final Node node = ((DOMSource) source).getNode();
                from = node != null ? node : document(null);
            } else if (source instanceof StreamSource || source instanceof SAXSource) {
                from = document(SAXSource.sourceToInputSource(source));
            } else {
                throw new TransformerException("Can't read a " + source);
            }
            if (result instanceof DOMResult) {
                final DOMResult to = (DOMResult) result;
                if (to.getNode() == null) to.setNode(document(null));
                final Node parent = to.getNode();
                final Document owner = parent instanceof Document ? (Document) parent : parent.getOwnerDocument();
                if (from instanceof Document) for (Node one = from.getFirstChild(); one != null; one = one.getNextSibling()) { if (one.getNodeType() != Node.DOCUMENT_TYPE_NODE) parent.insertBefore(owner.importNode(one, true), to.getNextSibling()); }
                else parent.insertBefore(owner.importNode(from, true), to.getNextSibling());
                return;
            }
            if (!(result instanceof StreamResult)) throw new TransformerException("Can't write a " + result);
            final StreamResult to = (StreamResult) result;
            OutputStream file = null;
            try {
                encoder = null;
                if (to.getWriter() != null) {
                    out = to.getWriter();
                } else {
                    OutputStream stream = to.getOutputStream();
                    if (stream == null) {
                        final String name = to.getSystemId();
                        if (name == null) throw new TransformerException("No output specified");
                        stream = file = new FileOutputStream(name.startsWith("file:") ? URI.create(name).getPath() : name);
                    }
                    out = new BufferedWriter(new OutputStreamWriter(stream, getOutputProperty(OutputKeys.ENCODING)));
                }
                final String encoding = getOutputProperty(OutputKeys.ENCODING);
                if (!encoding.toUpperCase(java.util.Locale.US).startsWith("UTF")) encoder = Charset.forName(encoding).newEncoder();
                step = -1;
                if (getOutputProperty(OutputKeys.INDENT).equals("yes")) {
                    final String amount = output.getProperty(INDENT_AMOUNT);
                    step = amount == null ? 0 : Integer.parseInt(amount);
                }
                all(from);
                out.flush();
            } catch (IOException e) {
                throw new TransformerException(e);
            } catch (IllegalArgumentException e) {
                throw new TransformerException(e);
            } finally {
                out = null;
                libcore.io.IoUtils.closeQuietly(file);
            }
        }

        private void all(Node from) throws IOException {
            final String method = getOutputProperty(OutputKeys.METHOD);
            if (method.equals("text")) {
                plain(from);
                return;
            }
            if (!method.equals("html") && !getOutputProperty(OutputKeys.OMIT_XML_DECLARATION).equals("yes")) {
                out.write("<?xml version=\"" + getOutputProperty(OutputKeys.VERSION) + "\" encoding=\"" + getOutputProperty(OutputKeys.ENCODING) + "\"");
                final String alone = getOutputProperty(OutputKeys.STANDALONE);
                out.write(alone == null ? "?>" : " standalone=\"" + alone + "\"?>");
                if (step >= 0) out.write('\n');
            }
            final DocumentType type = from instanceof Document ? ((Document) from).getDoctype() : null;
            final String system = getOutputProperty(OutputKeys.DOCTYPE_SYSTEM), open = getOutputProperty(OutputKeys.DOCTYPE_PUBLIC);
            final Node root = from instanceof Document ? ((Document) from).getDocumentElement() : from;
            if (system != null && root != null) out.write("<!DOCTYPE " + root.getNodeName() + (open == null ? " SYSTEM \"" : " PUBLIC \"" + open + "\" \"") + system + "\">" + (step >= 0 ? "\n" : ""));
            write(from, 0);
            if (step >= 0) out.write('\n');
        }
        private void plain(Node from) throws IOException {
            if (from.getNodeType() == Node.TEXT_NODE || from.getNodeType() == Node.CDATA_SECTION_NODE) out.write(from.getNodeValue());
            for (Node one = from.getFirstChild(); one != null; one = one.getNextSibling()) plain(one);
        }
        private void line(int depth) throws IOException {
            out.write('\n');
            for (int i = depth * step; i > 0; --i) out.write(' ');
        }
        private void write(Node node, int depth) throws IOException {
            switch (node.getNodeType()) {
            case Node.DOCUMENT_NODE:
            case Node.DOCUMENT_FRAGMENT_NODE: {
                boolean first = true;
                for (Node one = node.getFirstChild(); one != null; one = one.getNextSibling()) {
                    if (one.getNodeType() == Node.DOCUMENT_TYPE_NODE) continue;
                    if (step >= 0 && !first) line(0);
                    write(one, depth);
                    first = false;
                }
                return;
            }
            case Node.ELEMENT_NODE: {
                out.write('<');
                out.write(node.getNodeName());
                final NamedNodeMap attributes = node.getAttributes();
                for (int i = 0, n = attributes.getLength(); i < 2 * n; ++i) {   // the namespaces first, as Xalan does
                    final Node one = attributes.item(i % n);
                    if (one.getNodeName().startsWith("xmlns") != i < n) continue;
                    out.write(' ');
                    out.write(one.getNodeName());
                    out.write("=\"");
                    text(one.getNodeValue(), true);
                    out.write('"');
                }
                if (node.getFirstChild() == null) {
                    out.write("/>");
                    return;
                }
                out.write('>');
                boolean words = step < 0;   // text among the elements stays as it is
                for (Node one = node.getFirstChild(); !words && one != null; one = one.getNextSibling())
                    words = one.getNodeType() == Node.TEXT_NODE || one.getNodeType() == Node.CDATA_SECTION_NODE || one.getNodeType() == Node.ENTITY_REFERENCE_NODE;
                for (Node one = node.getFirstChild(); one != null; one = one.getNextSibling()) {
                    if (!words) line(depth + 1);
                    write(one, depth + 1);
                }
                if (!words) line(depth);
                out.write("</");
                out.write(node.getNodeName());
                out.write('>');
                return;
            }
            case Node.TEXT_NODE:
                text(node.getNodeValue(), false);
                return;
            case Node.CDATA_SECTION_NODE:
                out.write("<![CDATA[");
                out.write(node.getNodeValue().replace("]]>", "]]]]><![CDATA[>"));
                out.write("]]>");
                return;
            case Node.COMMENT_NODE:
                out.write("<!--");
                out.write(node.getNodeValue());
                out.write("-->");
                return;
            case Node.PROCESSING_INSTRUCTION_NODE: {
                final String data = node.getNodeValue();
                out.write("<?" + node.getNodeName() + (data == null || data.length() == 0 ? "" : " " + data) + "?>");
                return;
            }
            case Node.ENTITY_REFERENCE_NODE:
                out.write("&" + node.getNodeName() + ";");
                return;
            case Node.ATTRIBUTE_NODE:
                text(node.getNodeValue(), false);
                return;
            default:
            }
        }
        private void text(String text, boolean attribute) throws IOException {
            int kept = 0;
            for (int i = 0; i < text.length(); ++i) {
                final char c = text.charAt(i);
                String instead = null;
                int size = 1;
                if (c == '&') instead = "&amp;";
                else if (c == '<') instead = "&lt;";
                else if (c == '>') instead = "&gt;";
                else if (c == '"' && attribute) instead = "&quot;";
                else if (c == '\r' || attribute && (c == '\n' || c == '\t')) instead = "&#" + (int) c + ";";
                else if (c >= 0x80 && encoder != null && !encoder.canEncode(c)) {
                    final int point = text.codePointAt(i);
                    size = Character.charCount(point);
                    instead = "&#" + point + ";";
                }
                if (instead == null) continue;
                out.write(text, kept, i - kept);
                out.write(instead);
                i += size - 1;
                kept = i + 1;
            }
            out.write(text, kept, text.length() - kept);
        }
    }
}
