#!/usr/bin/env python3
"""
Reusable OTA uploader for Boyi AX1800M / Suding adapter (http://192.168.1.101/).
Replicates the exact chunked upload + MD5 check + submition.cgi + reboot.cgi flow from index.html.
"""
import hashlib
import http.client
import math
import os
import sys
import time
import urllib.parse

HOST = os.environ.get("JOLION_HOST", "192.168.1.101")
PORT = 80
CHUNK_SIZE = 10 * 1024  # 10 KiB, matching index.html


def build_multipart(field_name: str, filename: str, payload: bytes):
    boundary = "----WebKitFormBoundaryJolionOTA7MA4YWxkTrZu0gW"
    body = (
        f"--{boundary}\r\n"
        f'Content-Disposition: form-data; name="{field_name}"; filename="{filename}"\r\n'
        f"Content-Type: application/octet-stream\r\n\r\n"
    ).encode("ascii") + payload + f"\r\n--{boundary}--\r\n".encode("ascii")
    ctype = f"multipart/form-data; boundary={boundary}"
    return ctype, body


def post_chunk(filename: str, payload: bytes, retries: int = 5) -> str:
    ctype, body = build_multipart("chunk", filename, payload)
    last_err = None
    for attempt in range(1, retries + 1):
        try:
            conn = http.client.HTTPConnection(HOST, PORT, timeout=15)
            conn.request(
                "POST",
                "/cgi-bin/downfile.cgi",
                body=body,
                headers={"Content-Type": ctype, "Content-Length": str(len(body))},
            )
            resp = conn.getresponse()
            text = resp.read().decode("utf-8", errors="replace")
            conn.close()
            if resp.status == 200 and "success" in text:
                return text
            last_err = f"HTTP {resp.status}: {text.strip()}"
        except Exception as e:
            last_err = str(e)
        time.sleep(0.5)
    raise RuntimeError(f"Chunk upload failed for {filename}: {last_err}")


def http_get(path: str, timeout: int = 180) -> tuple[int, str]:
    conn = http.client.HTTPConnection(HOST, PORT, timeout=timeout)
    conn.request("GET", path)
    resp = conn.getresponse()
    text = resp.read().decode("utf-8", errors="replace")
    status = resp.status
    conn.close()
    return status, text


def main():
    if len(sys.argv) < 3:
        print(f"Usage: {sys.argv[0]} <local_tar_file> <remote_filename_no_dots>")
        sys.exit(1)

    local_path = sys.argv[1]
    remote_name = sys.argv[2]
    if "." in remote_name or ":" in remote_name:
        raise ValueError("remote_filename should not contain '.' or ':'")

    data = open(local_path, "rb").read()
    if len(data) <= CHUNK_SIZE:
        raise ValueError(f"Firmware file too small ({len(data)} bytes); must exceed {CHUNK_SIZE} bytes for chunked upload")
    md5_hex = hashlib.md5(data).hexdigest()
    total_chunks = math.ceil(len(data) / CHUNK_SIZE)

    print(f"Uploading {local_path} ({len(data)} bytes, md5={md5_hex}) to {HOST} as '{remote_name}' in {total_chunks} chunks...")
    t0 = time.time()

    for idx in range(total_chunks):
        chunk = data[idx * CHUNK_SIZE : (idx + 1) * CHUNK_SIZE]
        if idx == 0:
            fname = f"{remote_name}.0"
        elif idx == total_chunks - 1:
            fname = f"{remote_name}:{md5_hex}.2"
        else:
            fname = f"{remote_name}.1"

        resp_text = post_chunk(fname, chunk)
        if idx == 0 or (idx + 1) % 50 == 0 or idx == total_chunks - 1:
            pct = (idx + 1) * 100.0 / total_chunks
            print(f"  [{idx+1}/{total_chunks}] {pct:5.1f}% ({time.time()-t0:.1f}s)")
        if idx == total_chunks - 1:
            print("Final chunk response:", resp_text.strip())
            if "file check success" not in resp_text:
                raise RuntimeError(f"Device MD5 check did NOT succeed: {resp_text}")

    print(f"Upload + MD5 verification succeeded in {time.time()-t0:.1f}s.")
    print(f"Triggering /cgi-bin/submition.cgi?filename={remote_name}& ...")
    t1 = time.time()
    status, text = http_get(f"/cgi-bin/submition.cgi?filename={urllib.parse.quote(remote_name)}&", timeout=240)
    print(f"submition.cgi returned HTTP {status} in {time.time()-t1:.1f}s:")
    print(text.strip())

    if status != 200 or ("success download" not in text and "ota update ok" not in text):
        raise RuntimeError("OTA flash did NOT report success! Aborting reboot.")

    print("OTA update succeeded! Triggering /cgi-bin/reboot.cgi ...")
    try:
        r_status, r_text = http_get("/cgi-bin/reboot.cgi", timeout=10)
        print(f"reboot.cgi returned HTTP {r_status}: {r_text.strip()}")
    except Exception as e:
        print(f"reboot.cgi connection closed as expected during reboot: {e}")


if __name__ == "__main__":
    main()
