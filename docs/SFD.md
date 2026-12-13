# Online authorization (SFD)

Newer VW Group units (MQB Evo / MEB and later) protect coding and some adaptations with the manufacturer's online
authorization, "SFD" (Schutz der Fahrzeugdiagnose, protection of vehicle diagnostics). A unit accepts those writes only
after the manufacturer's authorization service unlocked it with a signed token. Independent workshops get these
tokens through their own account at the manufacturer (for example a GeKo / SFD workshop account), the same way
dealers do.

OPIS does the car side only:

1. It reads the unit's state: protection mode and current unlock (none, 90 minutes, 200 km, persistent) and role.
2. It asks the unit for a one-time challenge.
3. It gives the unit the token and shows the unit's verdict ("Unlock successful", "Signature validation error",
   "Token is not for this ECU"...).
4. It can end an unlock (needed for the persistent kind).

The routine and data identifiers and every status text come from your installation's shared library
`ES_LIBProteOfVehicDiagnV<n>`. The pack builder copies them into the pack (`"pvd"`). Nothing about SFD is hard-wired.

**OPIS never makes, keeps or changes a token.** The token comes from your account. There are two ways to get it:

* **Paste**: Coding > Online authorization > Unlock. Copy or share the challenge, get the token for it with your
  account, paste it and tap *Hand to the unit*.
* **Your own service**: set an HTTPS address (and an access key, sent as `Authorization: Bearer <key>`) under
  *My authorization service*. *Send to my service* POSTs the challenge there and hands the returned token to the unit.

## Service contract

Request (`POST`, `Content-Type: application/json`):

```json
{
  "format": "opis-sfd-request-1",
  "challenge": "D4 97 3E 2E A2 F2 FB B3 76 B4 D5 69 89 93 7E 94",
  "request": 2,
  "vin": "WVWZZZ...",
  "address": "17",
  "unit": "Instruments",
  "part": "5G1920...",
  "software": "0123",
  "hardware": "5G1920...",
  "serial": "..."
}
```

`request` is the kind of challenge the unit was asked for, as the library numbers it (2 = unlock request).

Answer: `{"token": "<hex bytes>"}` with HTTP 200, or `{"error": "<text>"}` with an error status. OPIS shows the text.

OPIS sends the challenge only to the address you set, and only when you tap *Send*.

## Trying it without a car

`tools/elm-sim/run.sh 35000 --stn --pack <pack.json> --sfd` protects the simulated gateway and instruments. For each
challenge the simulator prints a test token that only the simulator accepts (`"SIM"` + challenge XOR A5). It is a
test fixture with no relation to real signatures.
