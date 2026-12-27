Watch faces are DATA: one folder per face with a face.json. The three built-in faces (assets/faces/*.json) use exactly this format;
copy one, rename "name", and edit. A face that fails validation is simply not offered in Setup > Faces.

Canvas 410 x 502. Fonts (size): 0=20px 1=24px 2=28px bold 3=32px bold 4=48px bold 5=80px bold (digits only).
Common fields: type x y w h size color color2 align radius isz icon tap text label value badge dot labelsrc

TYPES
  time date seconds battery next_task weather label       text elements (x,y = centre; align left|center|right)
  ticks numerals hands date_window                         analog dial (x,y = dial centre, radius)
  circle  card  pill  chip  row_next  row_note  rings  link   complications
DATA SOURCES (value / badge / dot / labelsrc / rings[].src)
  tasks_todo alarm_next weather weather_cond link battery focus tasks_done timer notes_unsent next_task next_time last_note seconds
ICONS   tasks mail timer bt cloud alarm mic battery
TAP     tasks notes clock 2048 settings vault   (locked watch: asks for the PIN first)
While locked, no task or note text is ever shown — only counts.
See docs/FACES.md for every field.
