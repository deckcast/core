# dc_object

`dc_object` is layer 3 of core. It has the client for the S3 API of object stores: AWS S3, MinIO, Ceph RGW, Backblaze B2, Wasabi, Cloudflare R2 and others. It also finds the keys of a credential profile on this computer. It uses `dc_base` and `dc_net`. nlohmann/json reads the credential file; it is a private dependency.

The asset storage specification (`docs/specs/asset-storage.md`, section 16) gives the rules for object storages. Phase A5 builds them in two steps. This library is the first step. The second step adds object storages to `dc_assets`: mounts, scans and copies.

`dc_object` is built when `dc_net` is built. `DC_WITH_NET=OFF` turns off both.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/object/crypto.hpp` | `Sha256`, `sha256`, `hmac_sha256`, `to_hex` and `to_base64` from `deckcast/base/crypto.hpp`, with the names of `dc_object` |
| `deckcast/object/sigv4.hpp` | `Credentials`, `split_url`, `encode_path`, `amz_date`, `canonical_query`, `sign_request` and `presign_url` |
| `deckcast/object/s3.hpp` | `S3Location`, `S3Options`, `ObjectInfo`, `PutOptions`, `ListPage`, `UploadedPart`, `MultipartUpload` and `S3Client` |
| `deckcast/object/credentials.hpp` | `profile_variable_prefix`, `credentials_from_environment`, `credentials_from_file` and `load_credentials` |

These functions wait for the network. Do not use them on the audio thread.

## Signatures

`sign_request()` signs an `HttpRequest` with AWS Signature Version 4. It adds the `Host`, `x-amz-date` and `x-amz-content-sha256` headers, and `x-amz-security-token` for temporary keys. Then it signs each header of the request and adds `Authorization`. Add all other headers before the call. A second call replaces the signature.

`presign_url()` makes a URL that anyone can use until it expires: 1 second to 7 days. Only the `Host` header is signed, and the body is not signed.

The SHA-256 and HMAC-SHA-256 code is in this library. The signatures need only these two functions, so core does not use OpenSSL for them.

## S3Client

An `S3Client` sends the requests of one bucket through an `HttpClient` of `dc_net`. Each call signs its request with the clock of `S3Options`, and `send_with_retry()` of `dc_net` sends it. A retry follows a connection failure or a status of 429, 502, 503 or 504.

| Function | S3 operation | Notes |
| --- | --- | --- |
| `head_object` | HeadObject | Size, ETag, time, storage class and user metadata (`x-amz-meta-*`) |
| `get_object` | GetObject | A byte range. A range after the end gives an empty result. |
| `put_object` | PutObject | With `x-amz-checksum-sha256`, so that the service refuses a damaged body |
| `create_multipart_upload`, `upload_part`, `list_parts`, `complete_multipart_upload`, `abort_multipart_upload`, `list_multipart_uploads` | Multipart operations | SHA-256 checksums for each part. `list_parts` lets a stopped upload continue. |
| `list_objects` | ListObjectsV2 | One page of up to 1000 keys, and the common prefixes for a delimiter |
| `delete_object` | DeleteObject | A missing object is not an error |
| `copy_object` | CopyObject | In the bucket, with the metadata |
| `presign_get` | — | A read URL, 15 minutes by default |
| `create_bucket` | CreateBucket | For tests and for the setup of a new service |

`PutOptions` sets the content type, the storage class, the server-side encryption (`AES256` or `aws:kms:<key id>`), the user metadata, and `if_none_match`. With `if_none_match`, the write fails with `conflict` when an object has the key. `prepare_root()` of `dc_assets` will use it for the marker object.

`S3Location::path_style` selects the URL form. Path style (`https://endpoint/bucket/key`) is the default, because MinIO and Ceph usually need it. Virtual-host style (`https://bucket.endpoint/key`) is for AWS.

## Services other than AWS

The client works with each service that has the S3 API. It does not need the AWS SDK or an AWS account. Set these fields of `S3Location` for the service:

| Field | Use |
| --- | --- |
| `endpoint` | The URL of the service, with its port. For example `http://nas.local:9000` for MinIO on a NAS, or the endpoint that the provider documents. |
| `region` | The region that the service signs with. Most services other than AWS accept `us-east-1`; some use their own name, for example `auto` for Cloudflare R2. |
| `path_style` | ON (the default) for MinIO, Ceph RGW, Garage and most services on a local network. OFF for a service that only has virtual hosts. |
| `checksums` | ON (the default) sends the `x-amz-checksum-sha256` headers. Set it OFF for a service that refuses them. The signature still holds the SHA-256 of each body (`x-amz-content-sha256`), so the service still finds a damaged body. |
| `conditional_writes` | ON (the default) sends `If-None-Match: *` for `if_none_match`. Set it OFF for a service that does not support it. Then `put_object()` reads the key first. This check is not atomic: two writers at the same time can both write. |

The client uses only the basic operations of the API: no SDK-only features, no chunked upload encoding (`aws-chunked`), and no special headers of one provider. The CI tests use MinIO, not AWS.

## Errors

| Error | Cause |
| --- | --- |
| `not_found` | 404, or the codes `NoSuchKey`, `NoSuchBucket` and `NoSuchUpload` |
| `conflict` | 409 or 412: a condition failed, or the object changed |
| `io` | No answer, a refusal of the keys (401, 403), or another error of the service. The message has the code and the text of the service. |
| `parse` | The answer is not as the API documents it |
| `invalid_argument` | A bad key, range, part number, setting or empty keys. No request is sent. |

CompleteMultipartUpload and CopyObject can fail after the service sent the status 200. The client reads the body and gives the error.

Some services (for example MinIO and Seagate Lyve Cloud) give the stopped uploads of `list_multipart_uploads` only when the prefix is the full key of the object. Thus, to continue an upload, give the full key. On these services, a list with a shorter prefix can be empty. These services also remove old stopped uploads themselves (MinIO does this after 24 hours by default).

The response body of a read is in memory, so read a large object in ranges. The specification uses ranges of 8 MiB (`s3_range_bytes`) and parts of 64 MiB (`s3_part_bytes`). Make the curl client with a `max_body` that is larger than the range.

## Credentials

The database never holds a key (specification 16.2). The root of a mount of an object storage is the name of a credential profile. `load_credentials()` finds the keys of a profile in this order:

1. The environment variables `DECKCAST_S3_<PROFILE>_ACCESS_KEY_ID` and `DECKCAST_S3_<PROFILE>_SECRET_ACCESS_KEY`, and `DECKCAST_S3_<PROFILE>_SESSION_TOKEN` for temporary keys. `<PROFILE>` is the profile name in upper case, with `_` for each character that is not a letter or a digit.
2. The file `object-credentials.json` in the system settings folder.
3. The file `object-credentials.json` in the user settings folder.

The file has one object for each profile:

```json
{"media": {"access_key_id": "...", "secret_access_key": "..."}}
```

On Linux and macOS, the file must not be readable or writable by other accounts (use `chmod 600`). Else `credentials_from_file()` fails with `invalid_argument`. The keys of the role of a cloud computer (the profile `instance`) are not available yet: `load_credentials("instance")` gives `unsupported` when no other source has the profile.

## Tests

- `crypto_test.cpp` (in `dc_base`): the SHA-256 examples of NIST (also one million bytes in parts of different sizes), the HMAC-SHA-256 examples of RFC 4231, and the Base64 examples of RFC 4648.
- `sigv4_test.cpp`: the signature examples of the S3 API documentation (a GET with a range, a PUT with a storage class, a list, a query with an empty value) and its presigned URL example. The signatures must be the same. Also temporary keys, the URL parts and the canonical query.
- `s3_test.cpp`: each operation against a fake HTTP client. It checks the URLs, the headers, the signed header list, the XML answers, the error codes, and the settings for services without checksum headers or conditional writes.
- `xml_test.cpp`: the XML reader and the two time forms of the API.
- `credentials_test.cpp`: the variable names, the environment, the file, and the file permissions.
- `s3_server_test.cpp`: the operations against a real S3 service. Set `DC_TEST_S3` to `endpoint=...;bucket=...;access_key_id=...;secret_access_key=...;region=...` (and `path_style=0` for virtual hosts). Without the variable, the tests are skipped. The `linux-servers` CI job starts MinIO and runs them.

## Benchmarks

`dc_object_bench` measures:

- `BM_Sha256`: the SHA-256 of 1 MiB. About 187 MiB/s on the development container (GCC, Release), so a part of 64 MiB needs about 0.35 s.
- `BM_SignRequest`: the signature of one list request. About 14 µs.
