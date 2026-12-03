/* A root's name is as many of its directories' names as tell it from the other roots' (c_files_in_directories_of_one_name):
   other/audio/dummy/ and thing/video/dummy/, files given alone, are audio/dummy and video/dummy. But thing/audio/, a
   directory given, is audio, and this file below it is keyed audio/dummy/f.kpp, as other/audio/dummy/f.c is: one key
   for two files, and a path below the base that its key does not give. Each is an error, not one file of both written
   into other/audio/dummy/. */
int thingAudio(void)
{
  return 1;
}
