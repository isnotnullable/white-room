// SPDX-License-Identifier: MIT
package io.github.isnotnullable.whiteroom;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.ConnectException;
import java.net.HttpURLConnection;
import java.net.SocketTimeoutException;
import java.net.URL;
import java.net.UnknownHostException;
import java.nio.charset.StandardCharsets;
import javax.net.ssl.SSLException;

/** One blocking request. Called from native threads, see mobile_android.c. */
final class HttpCall {
    private static HttpCall current;            // the model request that stop() cuts off

    private HttpURLConnection connection;
    private InputStream in;
    private int status = -1;
    private String error = "";
    private volatile boolean stopped;

    static HttpCall open(byte[] method, byte[] url, byte[] headers, byte[] body, int timeout, boolean follow, boolean model) {
        HttpCall c = new HttpCall();
        if (model) synchronized (HttpCall.class) { current = c; }
        c.send(text(method), text(url), text(headers), body, timeout, follow);
        return c;
    }

    static void stop() {
        HttpCall c;
        synchronized (HttpCall.class) { c = current; }
        if (c == null) return;
        c.stopped = true;
        HttpURLConnection h = c.connection;
        if (h != null) new Thread(h::disconnect).start();
    }

    int status() { return status; }
    byte[] error() { return error.getBytes(StandardCharsets.UTF_8); }

    /** Bytes read, -1 at the end, -2 on an error. */
    int read(byte[] part) {
        try {
            return in == null ? -1 : in.read(part);
        } catch (IOException | RuntimeException e) {
            explain(e);
            return -2;
        }
    }

    void close() {
        synchronized (HttpCall.class) { if (current == this) current = null; }
        if (connection != null) connection.disconnect();
    }

    private static String text(byte[] b) { return new String(b, StandardCharsets.UTF_8); }

    private void send(String method, String url, String headers, byte[] body, int timeout, boolean follow) {
        try {
            HttpURLConnection h = (HttpURLConnection) new URL(url).openConnection();
            connection = h;
            h.setRequestMethod(method);
            h.setInstanceFollowRedirects(follow);       // never from https to http
            h.setConnectTimeout(30000);
            h.setReadTimeout((int) Math.min(timeout * 1000L, Integer.MAX_VALUE));
            h.setUseCaches(false);
            h.setRequestProperty("User-Agent", "img_edit_modern");
            for (String line : headers.split("\n")) {
                int colon = line.indexOf(':');
                if (colon > 0) h.setRequestProperty(line.substring(0, colon).trim(), line.substring(colon + 1).trim());
            }
            if (body != null) {
                h.setDoOutput(true);
                h.setFixedLengthStreamingMode(body.length);
                try (OutputStream out = h.getOutputStream()) { out.write(body); }
            }
            if (stopped) throw new IOException("stopped");
            int code = h.getResponseCode();
            in = code >= 400 ? h.getErrorStream() : h.getInputStream();
            status = code;
        } catch (IOException | RuntimeException e) {
            explain(e);
        }
    }

    private void explain(Exception e) {
        String host = connection != null ? connection.getURL().getHost() : "the server";
        if (stopped) error = "Stopped.";
        else if (e instanceof UnknownHostException) error = "The address was not found, or there is no network connection (" + host + ").";
        else if (e instanceof ConnectException) error = "Nothing answers at this address (" + host + ").";
        else if (e instanceof SocketTimeoutException) error = "The server took too long to answer (" + host + ").";
        else if (e instanceof SSLException) error = "The secure connection to " + host + " failed.";
        else error = "The connection to " + host + " failed.";
    }
}
