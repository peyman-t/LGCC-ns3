# ns-3 patch inventory

LGCC uses the TCP receive-window field as an in-band carrying-capacity signal.
ns-3's congestion-control interface receives `TcpSocketState`, but stock
ns-3.46.1 does not expose the last scaled peer receive window there.

`ns-3.46.1-peer-rwnd.patch` adds that state and updates it wherever
`TcpSocketBase` accepts a peer-window update. This is the only difference found
between the WSL working tree's tracked ns-3 source and stock ns-3.46.1.

`tools/apply-patches.sh` applies the patch idempotently. Keeping this as a small
patch against a pinned upstream submodule makes the dependency visible and
reviewable without maintaining an ns-3 fork.
