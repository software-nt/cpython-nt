/* NT 4 and Windows 9x need a base relocation table to move the forwarder
   DLL when its preferred address is occupied. The linker retains this
   self-reference so it emits a relocation even in a DLL with no code. */
const void *const legacy_abi_anchor = &legacy_abi_anchor;
