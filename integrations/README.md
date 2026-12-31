# integrations/

Third-party adapters outside the payment rails: ERP connectors (Phase 7),
KYC provider, sanctions/PEP screening. Mirror the gateway adapter pattern
(`gateways/GatewayAdapter.h`). Sources are collected by
`aux_source_directory(integrations)` in the top-level `CMakeLists.txt`.
