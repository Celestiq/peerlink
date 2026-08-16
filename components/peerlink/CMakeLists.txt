idf_component_register(
    SRCS "src/peerlink.c" "src/peerlink_protocol.c" "src/peerlink_identity.c"
         "src/peerlink_rs_client.c" "src/peerlink_ice.c"
         "third_party/monocypher/monocypher.c"
         "third_party/monocypher-ed25519/monocypher-ed25519.c"
         "third_party/sha256/sha256.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "third_party/monocypher" "third_party/monocypher-ed25519" "third_party/sha256"
    PRIV_REQUIRES nvs_flash mbedtls lwip freertos libjuice
)
