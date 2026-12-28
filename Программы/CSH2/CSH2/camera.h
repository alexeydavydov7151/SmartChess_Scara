#ifndef CAMERA_H
#define CAMERA_H

#include "photo_board.h"

struct CameraFrame {
    std::optional<Photo> photo;
    std::wstring error;
};

CameraFrame captureCameraFrame();

#endif
