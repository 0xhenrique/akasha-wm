(use-modules (gnu packages) (ice-9 rdelim) (ice-9 regex))

(define (nvidia-module-branch file)
  (and (file-exists? file)
       (let ((m (string-match "([0-9]+)\\.[0-9]+\\.[0-9]+"
                              (call-with-input-file file read-line))))
         (and m (match:substring m 1)))))

(define gl
  (let ((branch (nvidia-module-branch "/proc/driver/nvidia/version")))
    (if (and branch (pair? (find-packages-by-name "nvda" branch)))
        (string-append "nvda@" branch)
        "mesa")))

;; Xwayland links Mesa itself: on NVIDIA its glamor fails and X11 apps get
;; llvmpipe (the CPU). nonguix's replace-mesa grafts nvda in its place.
(define xwayland
  (let ((x (specification->package "xorg-server-xwayland")))
    (if (string=? gl "mesa")
        x
        ((module-ref (resolve-interface '(nonguix transformations)) 'replace-mesa)
         x #:driver (specification->package gl)))))

(concatenate-manifests
 (list
  (packages->manifest (list xwayland))
  (specifications->manifest
   `("meson" "ninja" "gcc-toolchain" "pkg-config" "git" "nss-certs"
     "wayland" "wayland-protocols" "libxkbcommon" "pixman" "libdrm" ,gl
     "libinput" "libseat" "eudev" "hwdata" "libdisplay-info"
     "libxcb" "xcb-util-wm" "xcb-util-renderutil"
     "cairo" "pango" "librsvg" "gdk-pixbuf" "xz" "swaybg"
     "coreutils" "bash" "gawk" "sed" "grep" "findutils" "procps" "diffutils"))))
