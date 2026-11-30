# SIP registration and RTP on the full r22 image

The registrar challenged a LAN phone with 401 and then accepted its second REGISTER. It verified the SHA-256 Digest response using a public fixture account. The first and second requests shared a Call-ID and used different sequence numbers. Captures on the untagged LAN and on voice VLAN 40 each recorded the request, challenge, authenticated retry and 200 response.

The same MIPS guest completed a separate outgoing call, carried RTP in both directions and relayed the BYE response to the LAN phone. The proxy ran under the unprivileged service account. The daemon executable matched the one in the signed package. The fixture also exercised switching voice modes and removing the optional proxy package.

The guest used the full r22 / port policy 27 / IPTV 15 SquashFS, a substitute Malta kernel and isolated LAN and provider TAPs. The SIP registrar and RTP peer shared an address in this call. Subscriber registration, inbound calling, 407 challenges and sustained call quality need separate tests. The qualification used synthetic credentials throughout. [Checks and packet capture hashes](qualification.json)

Run the existing proxy fixture with its usual kernel, rootfs, feed and output arguments and add the following options.

~~~text
--capture --register-digest
~~~
