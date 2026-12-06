package protocol

// Porting hooks for the differential corpus generator.
//
// These wrappers expose three unexported framing helpers to cmd/vectorgen so
// the C port can be checked against the real implementation instead of a
// re-implementation. They add no behaviour and are not used by the daemon.

// BuildTunnelResponseForVector exposes buildTunnelResponse.
func BuildTunnelResponseForVector(mode TunnelMode, payload []byte) []byte {
	return buildTunnelResponse(mode, payload)
}

// IsTunnelRequestForVector exposes isTunnelRequest.
func IsTunnelRequestForVector(packet []byte, mode TunnelMode) bool {
	return isTunnelRequest(packet, mode)
}

// TryParseTunnelForVector exposes tryParseTunnel.
func TryParseTunnelForVector(packet []byte, mode TunnelMode) (byte, []byte, bool) {
	return tryParseTunnel(packet, mode)
}
