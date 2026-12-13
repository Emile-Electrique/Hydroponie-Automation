# Micrologiciel ESP32

Code qui tourne sur l'ESP32 de la carte de contrôle.

## Structure proposée (projet PlatformIO)

```
micrologiciel_esp32/
├── platformio.ini          configuration de la carte (esp32dev) et des bibliothèques
├── include/
│   ├── broches.h           affectation des GPIO (doit correspondre à 02_architecture/interfaces.md)
│   ├── config.h            limites de sécurité : durée maximale d'une dose, délais
│   └── secrets.exemple.h   modèle pour le Wi-Fi ; copier en secrets.h (ignoré par Git)
├── src/
│   ├── main.cpp
│   ├── mesures.cpp         acquisition, filtrage, conversion
│   ├── dosage.cpp          dosage chronométré, temps cumulés, interverrouillages
│   ├── sorties.cpp         relais, ventilateur, état sûr
│   ├── reseau.cpp          protocole de commandes et télémétrie
│   └── affichage.cpp       écran TFT
└── test/                   tests unitaires (conversion pH, validation des commandes)
```

Ce n'est qu'une proposition : si le code existant est organisé autrement, on garde son organisation et on met ce README à jour.

## Compiler et téléverser

```bash
pio run                 # compiler
pio run -t upload       # téléverser sur l'ESP32 branché en USB
pio device monitor      # console série à 115200 bauds
```

## Points d'attention
- `broches.h` est la **seule** source des numéros de GPIO dans le code. Toute modification se reporte dans le [tableau des E/S](../../02_architecture/interfaces.md#2-entrées-et-sorties-de-lesp32).
- Forcer toutes les sorties à l'arrêt **avant** d'initialiser le Wi-Fi et l'écran (exigence ES-01).
- GPIO 34 est une entrée seulement, sans résistance de rappel interne.
- N'utiliser que l'ADC1 pour les mesures (l'ADC2 est indisponible quand le Wi-Fi est actif).
