#pragma once
// Public trust anchor only; private TLS key stays on the campus Pi.
constexpr char kDirectGatewayUrl[] = "https://arbor.device.rit.edu:18443/v1/poll";
constexpr char kDirectGatewayCa[] = R"CERT(-----BEGIN CERTIFICATE-----
MIIBuzCCAWCgAwIBAgIUGTawUUIwqHxqPiklse+dsOR3H0kwCgYIKoZIzj0EAwIw
HzEdMBsGA1UEAwwUYXJib3IuZGV2aWNlLnJpdC5lZHUwHhcNMjYxMDE2MjIxNTQy
WhcNMjcxMDE2MjIxNTQyWjAfMR0wGwYDVQQDDBRhcmJvci5kZXZpY2Uucml0LmVk
dTBZMBMGByqGSM49AgEGCCqGSM49AwEHA0IABFnb9KAqalykS6LnPXz0BBAy6k0a
syP8GOkJYrcI41Ut4qTEtjyvasGB/bGGtAVnnZnotC3+RzbGQIjBuqY+6SijejB4
MB0GA1UdDgQWBBTn4FQWqHsQrK2APANCQVIrhywc7zAfBgNVHSMEGDAWgBTn4FQW
qHsQrK2APANCQVIrhywc7zAlBgNVHREEHjAcghRhcmJvci5kZXZpY2Uucml0LmVk
dYcEgRUdEjAPBgNVHRMBAf8EBTADAQH/MAoGCCqGSM49BAMCA0kAMEYCIQD7r6G8
BlZNhKcS0BZQtX79uPw34/shrJw6YF/MqUHHdQIhAIlSjIB1ZqJP4SYvf4Aki8tN
mKT2hmtjPG8guViZzoJy
-----END CERTIFICATE-----
)CERT";
