# Face-pack validator.  make && ./facepack ../../sdcard_template/FACES/*/
FW  := ../..
SRC := facepack.cpp $(FW)/src/os/face_pack.cpp $(FW)/src/os/face_builtin_gen.cpp $(FW)/src/os/os_util.cpp

facepack: $(SRC) $(FW)/include/os/face_pack.h $(FW)/include/os/os_icon_names.h
	g++ -std=gnu++17 -O1 -w -I$(FW)/include -I$(FW)/tools/os_harness/third_party $(SRC) -o $@

clean:
	rm -f facepack
