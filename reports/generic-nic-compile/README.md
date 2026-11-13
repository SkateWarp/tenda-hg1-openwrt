# Generic Luna NIC compilation

The HG1 image builds `rtl9602c_eth.c`. The changed GPON callback is also used by the generic `luna_eth.c`, so the latter was compiled separately against the same staged Linux headers and saved compiler arguments. The sole configuration override, `CONFIG_LUNA_ETH=1`, selects its declarations in the shared header. The successful object is not linked into the HG1 image.

The initial check used the HG1 configuration without that override and correctly collided with the disabled driver's inline stub. Its original command and diagnostic are retained. Enabling the driver declaration resolved the check without changing production source. This establishes compilation of the full generic source and shared callback contract, not a linked firmware build or hardware qualification for another board.
