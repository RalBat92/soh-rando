# Objetos propios de RalBat para el Randomizer de Ship of Harkinian

Este parche agrega tres opciones nuevas al randomizer:

| Opción en el menú | Objeto | Qué bloquea hasta encontrarlo |
|---|---|---|
| **Shuffle Z-Targeting** | Esencia Feérica (*Fairy Essence*) | Todo lo que hace el botón Z: fijar blanco, modo paralelo, ataque con salto, saltos laterales y hacia atrás. |
| **Shuffle Roll** | Emblema de Agilidad (*Agility Emblem*) | Rodar (A mientras corres, y Z + A hacia adelante). |
| **Ocarina Notes Per Song** | 39 notas independientes | Cada canción solo funciona cuando tienes **sus propias** notas. Requiere **Shuffle Ocarina Buttons**. |

Las tres están en **Randomizer → Shuffles → Additional Items**.

Rama: `ralbat-rando` en `RalBat92/soh-rando`, basada en Ship of Harkinian 9.3.3 oficial.

---

## 1. Obtener el ejecutable

Cada vez que se sube un cambio a esta rama, GitHub Actions compila SoH para Windows, Linux y macOS (flujo `generate-builds`).

1. Entra a `https://github.com/RalBat92/soh-rando/actions` con tu cuenta.
2. Abre la ejecución más reciente de la rama `ralbat-rando` (debe tener la palomita verde).
3. Abajo, en **Artifacts**, descarga **soh-windows** (un .zip).
4. Descomprímelo en una carpeta nueva y abre `soh.exe`. La primera vez te pedirá tu ROM para generar `oot.o2r`, o puedes copiar ahí el `oot.o2r` de tu instalación actual.

GitHub borra los artifacts después de unos días; si ya no aparece, en esa misma página usa **Run workflow** sobre la rama para volver a compilar.

---

## 2. Cómo usar las opciones

1. Abre el menú de SoH → **Randomizer** → pestaña **Shuffles** → columna **Additional Items**.
2. Activa las que quieras:
   - **Shuffle Z-Targeting**
   - **Shuffle Roll**
   - **Shuffle Ocarina Buttons** y después **Ocarina Notes Per Song** (esta última aparece deshabilitada mientras la primera esté apagada).
3. Genera la semilla y crea un archivo nuevo con el randomizer.

Las partidas viejas siguen funcionando: si una partida no tiene estas opciones activadas, el juego se comporta igual que siempre.

---

## 3. Reglas que decidí (puedes pedir que se cambien)

### Esencia Feérica (botón Z)
- Sin ella, el botón Z no hace nada. Navi sigue avisando de los enemigos y C arriba sigue funcionando.
- Las fijaciones de cámara que el propio juego fuerza (por ejemplo, en algunas escenas) no se bloquean.
- **Lógica:** los ataques con salto necesitan Z. Donde la lógica exigía un ataque con salto (Skulltulas en paredes, interruptores o vasijas altas), sin la Esencia ahora pide algo de mayor alcance: bombas, bumerán, gancho, resortera o arco.

### Emblema de Agilidad (rodar)
- Sin él no se puede rodar. Si presionas A mientras corres, Link guarda el arma o Navi entra o sale del gorro, igual que cuando estás quieto.
- La voltereta automática al caer desde cierta altura **no** se bloquea, porque no es una acción que haga el jugador.
- **Lógica:** golpear árboles para tirar objetos (Treesanity, Skulltulas en árboles) requiere el Emblema. Romper cajas grandes requiere el Emblema, explosivos o el Martillo.

### Notas por canción
- Hay 39 notas en total: 9 canciones usan 3 botones y el Minueto, la Serenata y el Nocturno usan 4.
- Una canción solo se reconoce si tienes **todas sus notas**. Tener las notas de otra canción con los mismos botones no basta.
- **Ocarina libre:** cada nota que encuentres te deja presionar ese botón al tocar libremente. Así funcionan el juego de las ranas, el juego de memoria del Bosque Perdido y la canción del espantapájaros, que no son canciones con notas propias.
- El menú de pausa (pantalla del randomizer) muestra las 39 notas con su ícono. El viaje desde el menú de pausa (Pause Warp) también respeta las notas.
- **Modelo 3D:** corchea dorada con el símbolo de su botón (ver sección 4).

---

## 4. Modelos 3D e íconos

### Íconos (ya incluidos)
Están en `soh/assets/custom/textures/icon_item_static/`, en PNG RGBA de 32×32:

- `gFairyEssenceTex.rgba32.png`
- `gAgilityEmblemTex.rgba32.png`
- `gSongNoteATex`, `gSongNoteCUpTex`, `gSongNoteCDownTex`, `gSongNoteCLeftTex`, `gSongNoteCRightTex` (`.rgba32.png`)

Los saqué de tus imágenes. Si rediseñas un objeto, solo reemplaza el PNG con el mismo nombre y tamaño, y vuelve a compilar.

### Modelos 3D
Cuando Link levanta un objeto, se ve su modelo propio, low-poly y hecho a partir de tus diseños:

- **Esencia Feérica**: cristal azul facetado, marco dorado con punta de flecha y cuatro alas translúcidas.
- **Emblema de Agilidad**: bellota de madera con gajos, corona de hojas, tallo dorado enroscado, espiral dorada al frente y punta dorada.
- **Notas**: corchea dorada con el símbolo del botón (A, ▲, ▼, ◀, ▶) en relieve oscuro.

El dorado y el cristal usan el mismo brillo metálico que los objetos dorados del juego. La madera y las hojas usan color sólido con la iluminación del juego.

Los modelos están en `soh/assets/custom/objects/object_gi_fairy_essence`, `object_gi_agility_emblem` y `object_gi_song_note`. Se generan con los scripts de `tools/ralbat-models/`:

```bash
cd tools/ralbat-models
python3 build_assets.py ../../soh/assets/custom/objects
```

Para cambiar formas o colores, edita `fairy_essence.py`, `agility_emblem.py` o `song_note.py`, o los colores de `build_assets.py`, y vuelve a generar. Si prefieres modelar en Blender, exporta con Fast64 sobre esas mismas carpetas y con los mismos nombres de display list.

---

## 5. Plan de prueba

Nada de esto se ha probado dentro del juego: todos los archivos modificados compilan, pero falta jugarlo. Prueba en este orden:

1. **Sin opciones nuevas activadas:** genera una semilla normal y comprueba que Z, rodar y las canciones funcionan igual que antes.
2. **Shuffle Z-Targeting:** antes de la Esencia, Z no fija blanco ni activa el modo paralelo. Al recogerla aparece el ícono en el mensaje y Z vuelve a funcionar.
3. **Shuffle Roll:** antes del Emblema, A al correr no rueda. Al recogerlo se puede rodar. Prueba también Z + A hacia adelante sin enemigos cerca.
4. **Notas por canción:** con solo las notas de la Canción de Zelda, toca la Canción de Epona (mismos botones) y comprueba que **no** se reconoce. Después consigue sus notas y repite.
5. **Dark Link** (Templo del Agua): debe seguir rodando y fijando blanco normalmente.
6. **Tracker de objetos y menú de pausa:** el tracker debe mostrar la Esencia y el Emblema, y el menú de pausa además las 39 notas.
7. **Partida vieja:** carga una partida del randomizer creada antes del parche y comprueba que nada cambió.

Si algo falla, anota qué estabas haciendo y qué opciones tenía la semilla (o guarda el archivo de spoiler).
