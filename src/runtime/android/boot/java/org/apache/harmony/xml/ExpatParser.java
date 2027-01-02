// HydrogenVM's own: what Android's ExpatReader reads with. Android has a native library (Expat) for it; here it is KXmlParser.
package org.apache.harmony.xml;

import java.io.IOException;
import java.io.InputStream;
import java.io.Reader;
import java.net.URL;
import java.net.URLConnection;
import org.kxml2.io.KXmlParser;
import org.xml.sax.ContentHandler;
import org.xml.sax.Locator;
import org.xml.sax.SAXException;
import org.xml.sax.SAXParseException;
import org.xml.sax.ext.LexicalHandler;
import org.xml.sax.helpers.AttributesImpl;
import org.xmlpull.v1.XmlPullParser;
import org.xmlpull.v1.XmlPullParserException;

final class ExpatParser implements Locator {
    static final String CHARACTER_ENCODING = "UTF-16";
    private static final int TIMEOUT = 20 * 1000;
    private final KXmlParser parser = new KXmlParser();
    private final String encoding, publicId, systemId;
    private final ExpatReader reader;
    private final boolean spaces;
    private final AttributesImpl attributes = new AttributesImpl();

    ExpatParser(String encoding, ExpatReader reader, boolean processNamespaces, String publicId, String systemId) {
        this.encoding = encoding;
        this.reader = reader;
        this.spaces = processNamespaces;
        this.publicId = publicId;
        this.systemId = systemId;
    }

    void parseDocument(InputStream in) throws IOException, SAXException {
        try {
            parser.setInput(in, encoding);
        } catch (XmlPullParserException e) {
            throw wrong(e);
        }
        parse();
    }
    void parseDocument(Reader in) throws IOException, SAXException {
        try {
            parser.setInput(in);
        } catch (XmlPullParserException e) {
            throw wrong(e);
        }
        parse();
    }

    private SAXException wrong(XmlPullParserException e) {
        return new SAXParseException("At line " + getLineNumber() + ", column " + getColumnNumber() + ": " + e.getMessage(), this, e);
    }

    private void parse() throws IOException, SAXException {
        final ContentHandler to = reader.contentHandler;
        if (to != null) {
            to.setDocumentLocator(this);
            to.startDocument();
        }
        try {
            parser.setFeature(XmlPullParser.FEATURE_PROCESS_DOCDECL, true);
            parser.setFeature(XmlPullParser.FEATURE_PROCESS_NAMESPACES, spaces);
            for (int event = parser.nextToken(); event != XmlPullParser.END_DOCUMENT; event = parser.nextToken()) tell(event);
        } catch (XmlPullParserException e) {
            throw wrong(e);
        }
        if (reader.contentHandler != null) reader.contentHandler.endDocument();
    }

    private String full(String prefix, String name) { return prefix == null || prefix.length() == 0 ? name : prefix + ":" + name; }

    // The handlers are asked for anew each time: one may put another in its place while it reads (android.sax and many games).
    private void tell(int event) throws XmlPullParserException, IOException, SAXException {
        final ContentHandler to = reader.contentHandler;
        final LexicalHandler also = reader.lexicalHandler;
        switch (event) {
        case XmlPullParser.START_TAG: {
            if (to == null) return;
            final int depth = parser.getDepth();
            if (spaces)
                for (int i = parser.getNamespaceCount(depth - 1), end = parser.getNamespaceCount(depth); i < end; ++i) {
                    final String prefix = parser.getNamespacePrefix(i);
                    to.startPrefixMapping(prefix == null ? "" : prefix, parser.getNamespaceUri(i));
                }
            attributes.clear();
            for (int i = 0, count = parser.getAttributeCount(); i < count; ++i) {
                final String name = parser.getAttributeName(i);
                attributes.addAttribute(spaces ? parser.getAttributeNamespace(i) : "", spaces ? name : "", spaces ? full(parser.getAttributePrefix(i), name) : name, "CDATA", parser.getAttributeValue(i));
            }
            final String name = parser.getName();
            to.startElement(spaces ? parser.getNamespace() : "", spaces ? name : "", spaces ? full(parser.getPrefix(), name) : name, attributes);
            return;
        }
        case XmlPullParser.END_TAG: {
            if (to == null) return;
            final String name = parser.getName();
            to.endElement(spaces ? parser.getNamespace() : "", spaces ? name : "", spaces ? full(parser.getPrefix(), name) : name);
            if (!spaces) return;
            final int depth = parser.getDepth();
            for (int i = parser.getNamespaceCount(depth), from = parser.getNamespaceCount(depth - 1); --i >= from; ) {
                final String prefix = parser.getNamespacePrefix(i);
                to.endPrefixMapping(prefix == null ? "" : prefix);
            }
            return;
        }
        case XmlPullParser.CDSECT:
            if (also != null) also.startCDATA();
            text(to);
            if (also != null) also.endCDATA();
            return;
        case XmlPullParser.TEXT:
        case XmlPullParser.ENTITY_REF:
            text(to);
            return;
        case XmlPullParser.COMMENT:
            if (also != null) {
                final char[] text = parser.getText().toCharArray();
                also.comment(text, 0, text.length);
            }
            return;
        case XmlPullParser.PROCESSING_INSTRUCTION: {
            if (to == null) return;
            final String all = parser.getText();
            int end = 0;
            while (end < all.length() && all.charAt(end) > ' ') ++end;
            int data = end;
            while (data < all.length() && all.charAt(data) <= ' ') ++data;
            to.processingInstruction(all.substring(0, end), all.substring(data));
            return;
        }
        case XmlPullParser.DOCDECL:
            if (also != null) {
                also.startDTD(parser.getRootElementName(), parser.getPublicId(), parser.getSystemId());
                also.endDTD();
            }
            return;
        default:   // spaces outside of the document's element: nobody is told of them
        }
    }
    private void text(ContentHandler to) throws SAXException {
        final String text = parser.getText();
        if (to == null || text == null || text.length() == 0) return;
        final char[] all = text.toCharArray();
        to.characters(all, 0, all.length);
    }

    public String getPublicId() { return publicId; }
    public String getSystemId() { return systemId; }
    public int getLineNumber() { return parser.getLineNumber(); }
    public int getColumnNumber() { return parser.getColumnNumber(); }
    @Override public String toString() { return "Locator[publicId: " + publicId + ", systemId: " + systemId + ", line: " + getLineNumber() + ", column: " + getColumnNumber() + "]"; }

    static InputStream openUrl(String url) throws IOException {
        try {
            final URLConnection connection = new URL(url).openConnection();
            connection.setConnectTimeout(TIMEOUT);
            connection.setReadTimeout(TIMEOUT);
            connection.setDoInput(true);
            connection.setDoOutput(false);
            return connection.getInputStream();
        } catch (Exception e) {
            final IOException why = new IOException("Couldn't open " + url);
            why.initCause(e);
            throw why;
        }
    }
}
