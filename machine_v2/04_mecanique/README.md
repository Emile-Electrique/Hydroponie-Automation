# V2 · 04 · Mécanique et hydraulique

<p align="center">
  <img src="cao/assemblage/apercu_assemblage_v5.png" alt="Aperçu de l'assemblage v5 : châssis en profilés et trois niveaux de tuyaux en serpentin" width="45%">
  <br><em>Aperçu du modèle <code>assemblage_v5.glb</code></em>
</p>

## Ce que montre le modèle v5

| Élément | Constat dans le modèle |
|---|---|
| Châssis | Profilés à rainures, environ **710 × 1280 × 2000 mm** (profondeur × largeur × hauteur) |
| Culture | **3 niveaux**, avec 4 tuyaux percés par niveau, reliés en serpentin par des coudes |
| Fixation | Colliers sur les traverses (en vert) |

Si ce modèle représente bien la V2, la machine **inclut désormais le support de culture**, alors que la V1 se plaçait à côté d'une étagère existante. À confirmer (PO-21).

| Fichier | Format |
|---|---|
| [`assemblage_v5.glb`](cao/assemblage/assemblage_v5.glb) | glTF binaire : visionneuse web, Blender |
| [`assemblage_v4.usdz`](cao/assemblage/assemblage_v4.usdz) | USDZ : iPhone, iPad ou Mac (version précédente) |

## Installation des électrodes

D'après le [manuel du capteur](../../11_references/fiches_techniques/capteur_5_en_1/PHEC_5-en-1_manuel_V1.1.pdf) :

| | pH | Conductivité |
|---|---|---|
| Filetage | G 3/4″ | G 1/2″ |
| Pose immergée dans le réservoir | Possible | Possible |
| Pose en paroi | Inclinée de **15°**, jamais à l'horizontale | Possible |
| À éviter | Choc ou frottement sur le bulbe de verre ; laisser sécher l'électrode | Bulles d'air, tuyau partiellement rempli, électrode en retrait dans un raccord |

Placer les deux électrodes dans une zone brassée, **loin du point d'injection** des pompes. Les [règles d'installation de la V1](../../machine_v1/04_mecanique/hydraulique/README.md#règles-dinstallation) restent valables.

## À compléter (PO-21, PO-26)
- [ ] Type de profilé, diamètre des tuyaux, matériau des colliers (imprimés en 3D ?).
- [ ] Technique de culture et pente des tuyaux.
- [ ] Emplacement du réservoir, de l'électronique, des pompes et des électrodes.
- [ ] Diamètres et matériau des tubes de dosage, et leur compatibilité avec les correcteurs de pH.
- [ ] Fichiers sources de la CAO et export STEP.
- [ ] Séparation entre le secteur 120 V et les fluides.
