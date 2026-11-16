# Installing the MIB enumeration candidate

This controller retains the established saved-configuration, backup, signature, payload, optical-quiesce and original-bootloader gates. It pins compiled source f71dd5ff7fd5dd3ca9502e626f4a1742e903ad00, software qualification 0779b54a006baf8946667a5461e41bed762aa7f6 and sysupgrade SHA-256 6652bafb6d4e62e41b6b7f828b42e77a61d8946cbbc353bccff27f519982fe63. The installed predecessor is f8489f34eab004aa0462f50ff5c8714c4a2d5cb904f6ae5c02183b75256af3ab. Device helper code is byte-identical to the qualified predecessor; private metadata now identifies that actual installed image.

Runtime quiesce preserves the enabled startup preference and saved identity. A fresh complete 8 MiB backup and installed sysupgrade -T precede a single checkpointed launch. An uncertain launch is observed rather than repeated. Post-update checks retain exact padded payload, protected prefix, user configuration and authentication, Ethernet, HTTPS, running optics and clean NOR state. The expected LuCI package is release 15; the unchanged provisioner remains 1-r14. New live enumeration and power LED binding are checked separately after the base boot is verified.

The image remains a development candidate without fibre. A physical cold power cut is deferred. This preparation performs no device operation; physical results are added only after execution.

All thirty-five local controls pass with the exact signed inputs and synthetic transport. They neither import a device helper nor contact the HG1. The controller is ready for the authorized physical sequence; backup, preflight and installation results are not inferred from these controls.
