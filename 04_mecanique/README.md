# 04 · Mécanique et hydraulique

<p align="center">
  <img src="cao/assemblage/apercu_assemblage_v5.png" alt="Aperçu du modèle 3D : châssis en profilés et trois niveaux de tuyaux en serpentin" width="45%">
  <br><em>Aperçu du modèle <code>assemblage_v5.glb</code></em>
</p>

## Structure

Ce que montre le modèle le plus récent :

| Élément | Constat dans le modèle |
|---|---|
| Châssis | Profilés à rainures, environ **710 × 1280 × 2000 mm** (profondeur × largeur × hauteur) |
| Culture | **3 niveaux** de 4 tuyaux percés, reliés en serpentin par des coudes |
| Fixation | Colliers sur les traverses (en vert) |

## Modèles 3D

| Fichier | Contenu | Pour l'ouvrir |
|---|---|---|
| [`assemblage_v5.glb`](cao/assemblage/assemblage_v5.glb) | Structure, modèle actuel | Visionneuse web, Blender |
| [`assemblage_v4.usdz`](cao/assemblage/assemblage_v4.usdz) | Structure, itération précédente du modèle | iPhone, iPad ou Mac |
| [`carte_de_controle_3d.step`](cao/composants/carte_de_controle_3d.step) | Carte de contrôle avec ses composants | Tout logiciel de CAO |
| [`esp32_30pin.*`](cao/composants/) | Module ESP32 30 broches | SolidWorks, Creo, Parasolid, IGES |

Le caisson en bois du premier prototype est dans les [archives](../archives/README.md).

## Installation des électrodes

D'après le [manuel du capteur](../06_BOM/fiches_techniques/capteur_5_en_1/PHEC_5-en-1_manuel_V1.1.pdf) :

| | pH | Conductivité |
|---|---|---|
| Filetage | G 3/4″ | G 1/2″ |
| Pose immergée dans le réservoir | Possible | Possible |
| Pose en paroi | Inclinée de **15°**, jamais à l'horizontale | Possible |
| À éviter | Choc ou frottement sur le bulbe de verre ; laisser sécher l'électrode | Bulles d'air, tuyau partiellement rempli, électrode en retrait dans un raccord |

## Réservoir et tubes de dosage

1. Placer les électrodes dans une zone brassée, **loin du point d'injection**, pour mesurer la solution mélangée et non le concentré.
2. Injecter dans le courant de la pompe de circulation, jamais sur les électrodes ni sur les racines.
3. Empêcher les flacons de se vider par gravité quand les pompes sont arrêtées : boucle haute ou clapet anti-retour.
4. Garder le secteur 120 V physiquement séparé des fluides.

## À compléter (PO-21, PO-26)
- [ ] Type de profilé, diamètre des tuyaux, matériau des colliers.
- [ ] Technique de culture et pente des tuyaux.
- [ ] Emplacement du réservoir, de l'électronique, des pompes et des électrodes.
- [ ] Diamètres et matériau des tubes de dosage, et leur résistance aux correcteurs de pH.
- [ ] Fichiers sources de la CAO et export STEP.
