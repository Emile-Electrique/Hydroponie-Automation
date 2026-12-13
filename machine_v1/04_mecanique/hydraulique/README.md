# Hydraulique

La carte de contrôle ne fait qu'une partie du travail : la machine s'inscrit dans un circuit hydraulique plus large. Ce document décrit ce circuit et les règles d'installation des sondes et des points d'injection.

## Installation de référence (prototype 1)

<p align="center">
  <img src="../../../10_journal/photos/2026/PXL_20260508_174251122.jpg" alt="Support de culture et réservoir" width="70%">
</p>

| Élément | Description |
|---|---|
| Réservoir | Bac de 100 L placé sous le support de culture |
| Support de culture | Étagères à plateaux superposés, retour au réservoir par tuyaux annelés *(technique de culture à préciser : NFT, eau profonde, flux et reflux…)* |
| Circulation | Pompe submersible 120 V commandée par la machine |
| Aération | Pompe à air et diffuseur (non commandés par la machine pour l'instant) |
| Dosage | 4 pompes péristaltiques ; aspiration dans les bidons, refoulement dans le réservoir |

## Schéma de principe

```mermaid
flowchart TB
    subgraph Bidons
        A["Nutriment A"]
        B["Nutriment B"]
        M["pH−"]
        P["pH+"]
    end
    A --> P1["Pompe P1"]
    B --> P2["Pompe P2"]
    M --> P3["Pompe P3"]
    P --> P4["Pompe P4"]
    P1 & P2 & P3 & P4 --> INJ["Point d'injection<br/>(zone de brassage)"]
    INJ --> RES[("Réservoir 100 L")]
    RES --> PS["Pompe submersible"]
    PS --> CULT["Plateaux de culture"]
    CULT -->|"retour par gravité"| RES
    RES -.-> S["Sondes pH, CE, OD, T<br/>(loin de l'injection)"]
```

## Règles d'installation

1. **Sondes représentatives** : placer les sondes dans une zone bien brassée du réservoir, **loin du point d'injection**, pour mesurer la solution mélangée et non le concentré.
2. **Aucun concentré sur les sondes ni sur les racines** : injecter dans le flux de la pompe de circulation ou près de son aspiration.
3. **Anti-siphon** : les tubes de dosage ne doivent pas pouvoir se vider par gravité quand la pompe est arrêtée (boucle haute ou clapet anti-retour).
4. **Délai de mélange** : après une dose, attendre que la circulation ait homogénéisé le réservoir avant de mesurer de nouveau. La durée est à déterminer par essai.
5. **Entretien** : pouvoir vidanger, rincer et nettoyer sans laisser de grands volumes de solution stagnante.
6. **Tubes des pompes** : tube silicone (durée de vie ≥ 200 h) ou PharMed BPT (≥ 1000 h) selon la fiche Kamoer. Prévoir leur remplacement dans le plan de maintenance.

## À documenter
- [ ] Longueur et diamètre de chaque tube.
- [ ] Hauteur d'aspiration et de refoulement des pompes doseuses (influence sur le débit).
- [ ] Modèle et débit de la pompe submersible.
- [ ] Position mesurée des sondes et du point d'injection (photo annotée).
- [ ] Délai de mélange mesuré (essai ESS-12).
