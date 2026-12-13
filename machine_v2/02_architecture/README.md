# V2 · 02 · Architecture

La chaîne de mesure est choisie ([DEC-011](../../00_gestion_projet/registre_decisions.md)). Le reste de l'architecture est à définir, à partir du [document de la V1](../../machine_v1/02_architecture/README.md).

## Chaîne de mesure et dosage

```mermaid
flowchart LR
    ALIM["12 V c.c."] --> TX
    PH["Électrode de pH"] -->|"BNC"| TX["Transmetteur PHEC 5-en-1<br/>rail DIN"]
    EC["Électrode de conductivité<br/>et sonde de température"] -->|"T+ T− C+ C−"| TX
    TX -->|"RS485 (A, B)<br/>Modbus RTU"| MOD["Module RS485 vers TTL"]
    MOD -->|"UART 3,3 V"| ESP["ESP32"]
    ESP -->|"commande 12 V"| POMPES["Pompes doseuses<br/>INTLLAB"]
    ESP <-->|"Wi-Fi"| SRV["Supervision"]
```

Le câblage détaillé, borne par borne, est dans [interfaces.md](interfaces.md).

## Ce qui change par rapport à la V1

| | V1 | V2 |
|---|---|---|
| Appareils de mesure | Un transmetteur de pH et un module de conductivité **séparés** | **Un seul transmetteur** pour le pH, la conductivité et la température |
| Liaison vers l'ESP32 | Signaux analogiques (4–20 mA et tension) | Liaison **numérique** RS485, contrôlée par somme CRC |
| Isolation annoncée | Sortie 4–20 mA du pH isolée ; module de conductivité non documenté | Alimentation (1500 V c.c.) et RS485 isolées |
| Entrées de l'ESP32 | 3 entrées analogiques | 2 broches (UART) |
| Alimentation du capteur | 120 V c.a. pour le transmetteur de pH | 12 V c.c. |

Les points ouverts PO-05, PO-06, PO-11 et PO-16 de la V1, tous liés aux entrées analogiques ou au transmetteur de pH, ne concernent donc plus la V2.

## À produire
- [ ] Diagramme de blocs complet de la V2.
- [ ] Tableau des sous-systèmes.
- [ ] Comportement en cas de défaut. En particulier : **aucune dose si le capteur ne répond plus**, car il porte désormais toutes les mesures (risque R-13).
