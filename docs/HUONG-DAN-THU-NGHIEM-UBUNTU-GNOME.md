# Hướng dẫn thử nghiệm 1807TailRemote trên Ubuntu GNOME

Tài liệu độc lập để gửi cho người thử nghiệm. Thực hiện trên máy Ubuntu cần được điều khiển, trừ những bước ghi rõ là làm trên thiết bị xem.

## 1. Mục tiêu và phạm vi

Xác nhận bản thử nghiệm có thể chia sẻ màn hình GNOME Wayland, điều khiển chuột/bàn phím, truyền âm thanh, gửi file và xử lý đúng việc cấp/thu hồi quyền.

Backend GNOME hiện là bản thử nghiệm. Build, test giao thức mô phỏng và kiểm tra bộ nhớ đã qua trong Ubuntu WSL; chưa thay thế việc thử truyền hình/âm thanh trên một desktop GNOME thật có GPU.

Các giới hạn đã biết, không tính là lỗi khi thử:

- Mỗi tiến trình host chia sẻ một màn hình được chọn tại máy Ubuntu.
- Cần đăng nhập desktop và chấp nhận hộp thoại chia sẻ tại máy Ubuntu khi khởi động host. Chưa lưu quyền để tự khôi phục qua lần chạy sau.
- Chưa hỗ trợ Xorg, headless, màn hình ảo, Match screen, thay đổi độ phân giải từ viewer hoặc mở khóa màn hình đăng nhập.
- Cần encoder GPU NVENC hoặc VA-API; chưa có encoder phần mềm dự phòng.
- Clipboard phụ thuộc phiên bản và quyền của portal. Portal cũ có thể không hỗ trợ.
- Con trỏ được ghép vào video; không yêu cầu nút ẩn con trỏ hoạt động riêng theo viewer.
- Chưa hỗ trợ nhận diện cửa sổ/thư mục để thả file như backend Hyprland; thử gửi vào Downloads/Desktop.

## 2. Chuẩn bị

Máy host:

- Ubuntu 24.04 trở lên, desktop GNOME, phiên đăng nhập Wayland.
- GPU Intel/AMD có VA-API hoặc NVIDIA có driver và NVENC phù hợp.
- Internet để tải dependency khi build/cài đặt.
- Quyền sudo để cài gói. Chạy TailRemote bằng tài khoản desktop bình thường, không chạy bằng sudo.

Thiết bị xem:

- Một máy tính khác có trình duyệt cập nhật; nên dùng Chrome/Chromium hoặc Edge cho lượt thử đầu.
- Cùng mạng LAN với máy Ubuntu. Thử thêm điện thoại/máy tính bảng sau khi máy tính kết nối được.
- Với lượt thử LAN đầu tiên, tạm tránh mạng Wi-Fi khách có tính năng cô lập thiết bị.

Kiểm tra phiên desktop bằng Terminal trong GNOME:

```bash
cat /etc/os-release
printf 'Session: %s\nDesktop: %s\nWayland: %s\n' \
  "$XDG_SESSION_TYPE" "$XDG_CURRENT_DESKTOP" "$WAYLAND_DISPLAY"
```

Mong đợi `Session: wayland`, Desktop có GNOME/ubuntu và Wayland có giá trị. Nếu là `x11`, đăng xuất rồi chọn phiên Ubuntu Wayland trong màn hình đăng nhập nếu máy có lựa chọn đó. Không thử bản backend này qua một phiên SSH thuần túy.

## 3. Nhận đúng bản mã nguồn hoặc gói cài

Chọn một trong hai cách dưới đây.

### Cách A — Build tại máy Ubuntu cần thử (ưu tiên)

Nhận bản ZIP hoặc thư mục mã nguồn chứa đúng các thay đổi GNOME đang thử từ người gửi. Giải nén, mở Terminal tại thư mục gốc dự án — nơi có các thư mục `linux`, `tailrtc`, `web`.

Chỉ tải bản release hoặc clone kho chính chưa chắc có các thay đổi chưa được đẩy lên. Kiểm tra trước:

```bash
test -f linux/build-ubuntu.sh && \
test -f linux/src/tr_desktop_portal.c && \
test -f web/index.html && \
echo 'Da co ma nguon GNOME can thu'
```

Nếu không có dòng xác nhận, dừng và yêu cầu người gửi cung cấp đúng bộ mã nguồn.

Cài công cụ build:

```bash
sudo apt-get update
sudo apt-get install -y build-essential cmake ninja-build pkg-config \
  libwayland-dev wayland-protocols libpipewire-0.3-dev libglib2.0-dev \
  curl bzip2 dpkg-dev dbus-daemon python3
```

Build, chạy test tự động và tạo gói:

```bash
bash linux/build-ubuntu.sh
```

Mong đợi lệnh kết thúc thành công, CTest báo không có test thất bại và tạo file `.deb` trong `.build/ubuntu-gnome/`. Build lần đầu cần tải và biên dịch Mbed TLS.

Cài gói vừa tạo:

```bash
sudo apt-get install ./.build/ubuntu-gnome/tailremote_*.deb
```

Nếu thư mục chứa nhiều phiên bản `.deb`, chỉ định chính xác một file cần cài thay cho ký tự `*`.

Nếu build báo `pipefail` hoặc có ký tự `\r`, bản sao script có thể đã đổi sang xuống dòng Windows. Chuyển riêng hai script sang LF rồi chạy lại:

```bash
sed -i 's/\r$//' linux/build-ubuntu.sh tailrtc/scripts/build_mbedtls_min.sh
bash linux/build-ubuntu.sh
```

### Cách B — Cài gói .deb được người gửi cung cấp

Gói phải phù hợp kiến trúc CPU và phiên bản Ubuntu của máy thử. Gói build trên Ubuntu 26.04 WSL có thể yêu cầu thư viện mới hơn và không cài được trên Ubuntu 24.04. Nếu gặp lỗi dependency phiên bản, dùng cách A; không ép cài bằng cách bỏ qua dependency hoặc nâng thư viện hệ thống thủ công.

Ví dụ, khi file được gửi nằm trong Downloads:

```bash
cd ~/Downloads
dpkg --print-architecture
dpkg-deb --info ./tailremote_*.deb
sudo apt-get install ./tailremote_*.deb
```

Thay ký tự `*` bằng đúng tên file nếu có nhiều gói trong Downloads.

### Kiểm tra sau cài đặt

```bash
command -v tailremote
tailremote --version
tailremote status
```

Phiên bản phải ghi nền tảng `linux/gnome-portal`. Nếu ghi `linux/hyprland` hoặc `linux/omarchy`, đó chưa phải binary GNOME cần thử.

Khi host chưa chạy, `tailremote status` báo Not running và trả mã thoát khác 0 là bình thường. Lệnh status không được mở hộp thoại xin quyền chia sẻ.

## 4. Khởi động lượt thử LAN

Để tránh chạy trùng với dịch vụ đã cài từ trước:

```bash
systemctl --user stop tailremote-host.service
```

Nếu báo chưa có unit thì có thể bỏ qua. Trong Terminal tại desktop GNOME, chạy:

```bash
tailremote up --direct --no-serve
```

Sau đó:

1. Quan sát hộp thoại GNOME tại máy Ubuntu.
2. Chọn một màn hình; cho phép chia sẻ và điều khiển bàn phím/con trỏ nếu có lựa chọn đó.
3. Chờ Terminal in `Viewer URL` và giữ Terminal này mở.
4. Trên thiết bị xem, mở nguyên vẹn Viewer URL, bao gồm phần `?token=...`.
5. Chọn màn hình/chức năng kết nối theo giao diện viewer nếu cần.

Mong đợi thấy desktop Ubuntu và điều khiển được. Không dùng địa chỉ `127.0.0.1` trên thiết bị xem. Nếu URL chọn nhầm card mạng, đối chiếu `hostname -I` tại host và dùng địa chỉ LAN phù hợp, giữ nguyên cổng và token.

Direct mode mặc định dùng TCP 7442 cho giao diện; WebRTC dùng thêm UDP động giữa hai thiết bị. Nếu không kết nối được, kiểm tra mạng/firewall theo phần 8. Không tắt toàn bộ firewall để thử.

URL Direct chứa token cấp quyền truy cập. Chỉ gửi cho thiết bị thử tin cậy; không đưa vào ảnh chụp, diễn đàn hoặc báo lỗi công khai. Lượt thử đầu chỉ thực hiện trong LAN/VPN riêng.

## 5. Các bài thử bắt buộc

Ghi kết quả từng mục: **Đạt / Lỗi / Không hỗ trợ / Chưa thử**, kèm mô tả nếu có lỗi.

| Mã | Thao tác | Tiêu chí đạt |
| --- | --- | --- |
| T01 | Để desktop đứng yên, kết nối viewer mà không di chuột tại host | Có hình trong vài giây; không phải tạo thay đổi trên desktop mới hiện hình |
| T02 | Mở ứng dụng, kéo cửa sổ, cuộn trang, phát video khoảng 2 phút | Hình cập nhật; không đen màn hình, sai màu, lật ngược hoặc sọc; ghi nhận độ trễ |
| T03 | Đưa chuột tới bốn góc và giữa màn hình | Con trỏ/điểm bấm khớp nội dung, đặc biệt khi host dùng scale HiDPI |
| T04 | Nhấp trái/phải, nhấp đôi, kéo cửa sổ, chọn đoạn văn bản, cuộn lên/xuống | Đúng thao tác; không bị giữ chuột sau khi thả |
| T05 | Trong trình soạn thảo, gõ chữ/số, Enter, Backspace, Delete, mũi tên; thử Shift và Ctrl+A/C/V | Nhận đúng phím và tổ hợp; không bị kẹt Ctrl/Shift/Alt |
| T06 | Thử Alt+Tab và phím Super nếu trình duyệt/hệ điều hành viewer cho phép gửi | Ghi rõ host hay viewer nhận tổ hợp; nếu viewer chặn, thử lại ở chế độ toàn màn hình và ghi giới hạn |
| T07 | Bật âm thanh trong viewer nếu có; phát âm thanh/video tại Ubuntu, nhấp vào viewer nếu trình duyệt chặn tự phát | Viewer nghe được âm thanh hệ thống; không chỉ thu micro; không rè/ngắt kéo dài |
| T08 | Gửi một file văn bản và một file ảnh vào Downloads, sau đó Desktop | File tới đúng thư mục, tên/nội dung đúng và mở được |
| T09 | Trên thiết bị gửi, tính SHA-256 một file lớn hơn, gửi sang Ubuntu rồi tính lại bằng `sha256sum ten-file` | Hai hash trùng nhau; ghi kích thước file và thời gian truyền |
| T10 | Copy đoạn văn bản ngắn Ubuntu → viewer và viewer → Ubuntu bằng chức năng clipboard của ứng dụng | Dán đúng nội dung nếu cả portal và trình duyệt hỗ trợ; nếu không, ghi thông báo chính xác |
| T11 | Ngắt kết nối viewer rồi kết nối lại 3 lần | Có hình và điều khiển trở lại; không kẹt phím/chuột, không cần khởi động lại host |
| T12 | Dùng nút/chỉ báo chia sẻ của GNOME để dừng chia sẻ | Host ngừng cung cấp hình mới và ngừng điều khiển; ảnh cuối có thể còn trên viewer nhưng thao tác mới không tác động host |
| T13 | Sau T12, khởi động lại host rồi cấp quyền lại | Tạo được phiên chia sẻ mới và kết nối lại được |
| T14 | Đóng host bằng Ctrl+C; chạy lại rồi bấm Hủy/Từ chối trong hộp thoại | Host thoát với thông báo rõ; không tự hỏi quyền liên tục |
| T15 | Chạy và điều khiển liên tục khoảng 15 phút | Không crash, mất kết nối lặp lại, kẹt thao tác hoặc tăng tài nguyên bất thường |

Lưu ý cho T05: gõ tiếng Việt còn phụ thuộc bộ gõ và layout bàn phím tại host/viewer. Thử ASCII trước để tách lỗi ánh xạ phím khỏi lỗi bộ gõ; sau đó thử tiếng Việt và ghi tên bộ gõ đang dùng.

Lưu ý cho T10: HTTP LAN có thể bị trình duyệt hạn chế API clipboard. Lỗi clipboard cần phân biệt: portal không hỗ trợ, chưa được cấp quyền, hay trình duyệt yêu cầu HTTPS/thao tác người dùng. Không coi clipboard thành công chỉ vì nút Copy hiện đã bấm.

Khi GNOME đã thu hồi quyền ở T12, khởi động lại host để xin quyền mới; không mong đợi host tự vượt qua việc thu hồi quyền.

## 6. Các bài thử mở rộng

### Điện thoại/máy tính bảng

- Mở Viewer URL trên thiết bị cùng LAN.
- Thử chạm để nhấp, kéo, cuộn, nhập chữ và các nút modifier có trong viewer.
- Xoay dọc/ngang; kiểm tra vị trí bấm vẫn chính xác.
- Chuyển ứng dụng rồi quay lại viewer; ghi nhận khả năng tiếp tục phiên.

### Đa màn hình và HiDPI

- Nếu host có nhiều màn hình, dừng host, chạy lại và chọn từng màn hình trong GNOME.
- Với mỗi màn hình, thử bốn góc, kéo cửa sổ và clipboard nếu có.
- Ghi độ phân giải và tỷ lệ scale trong Settings → Displays, ví dụ 1920×1080/100% hoặc 3840×2160/200%.
- Một phiên chỉ chia sẻ màn hình đã chọn. Không yêu cầu tạo màn hình ảo hoặc đổi màn hình trực tiếp mà không xin phiên mới.

### Tailscale và HTTPS (khi đã có cấu hình)

Chỉ làm nếu cả hai thiết bị đã tham gia cùng tailnet và HTTPS/Serve đã được cấu hình. Dừng lượt Direct bằng Ctrl+C rồi chạy:

```bash
tailremote up
```

Cấp quyền GNOME và mở Viewer URL HTTPS được in ra. Thử lại hình, điều khiển và clipboard. Ghi rõ kết quả thuộc LAN Direct hay Tailscale HTTPS. Không tự thay chính sách tailnet hoặc router để hoàn thành bài thử.

### Dịch vụ tự chạy theo phiên đăng nhập

Phần này dùng cấu hình mặc định của dịch vụ là Tailscale mode; nên thử sau khi lượt Tailscale ở trên hoạt động. Lượt LAN Direct trong Terminal không tự chuyển cấu hình cho dịch vụ.

Dừng host đang chạy trong Terminal trước, rồi:

```bash
systemctl --user daemon-reload
systemctl --user enable --now tailremote-host.service
systemctl --user status tailremote-host.service --no-pager
```

- Cấp quyền trong hộp thoại GNOME; kiểm tra `tailremote status` và kết nối viewer.
- Mở Hub bằng `tailremote panel`; kiểm tra trạng thái và QR nếu có.
- Đăng xuất, đăng nhập lại; mong đợi dịch vụ xin quyền cho phiên mới, không tự chia sẻ khi chưa được duyệt.
- Thử Hủy một lần. Dịch vụ có thể ở trạng thái failed với mã 2, nhưng không được hỏi quyền lặp lại. Muốn thử lại, dùng `systemctl --user restart tailremote-host.service`.
- Logout sẽ ngắt phiên đang chia sẻ. Chưa yêu cầu mở khóa hay tiếp tục điều khiển màn hình đăng nhập.

Để dừng tự khởi động sau khi thử:

```bash
systemctl --user disable --now tailremote-host.service
```

### Giữ máy thức

Ghi lại thời gian tự khóa/ngủ hiện tại trong Settings. Khi một viewer đang kết nối, để yên máy qua khoảng thời gian đó rồi kiểm tra hình/điều khiển. Sau khi ngắt viewer, kiểm tra máy có trở lại chính sách khóa/ngủ bình thường. Ghi kết quả; không thay chính sách quản trị hoặc tắt bảo vệ màn hình vĩnh viễn.

## 7. Thu thập thông tin khi có lỗi

Không đóng Terminal host ngay khi gặp lỗi. Ghi lại mã bài thử, thao tác gây lỗi, giờ xảy ra và thông báo xuất hiện. Chụp ảnh vùng lỗi nếu không lộ nội dung riêng tư hoặc token.

Mở Terminal khác tại Ubuntu để tạo báo cáo môi trường:

```bash
{
  date --iso-8601=seconds
  cat /etc/os-release
  uname -m
  printf '\nSESSION=%s\nDESKTOP=%s\nWAYLAND=%s\n' \
    "$XDG_SESSION_TYPE" "$XDG_CURRENT_DESKTOP" "$WAYLAND_DISPLAY"
  command -v tailremote
  tailremote --version
  tailremote status
  command -v lspci >/dev/null && lspci | grep -Ei 'vga|3d|display'
  systemctl --user status xdg-desktop-portal.service \
    xdg-desktop-portal-gnome.service pipewire.service wireplumber.service --no-pager
} > "$HOME/tailremote-test-report.txt" 2>&1
```

Nếu thử bằng dịch vụ, lấy thêm log:

```bash
journalctl --user -u tailremote-host.service -n 150 --no-pager \
  > "$HOME/tailremote-host-log.txt"
```

Nếu chạy bằng Terminal, sao chép phần output tương ứng từ Terminal đó; journal của dịch vụ không chứa log của tiến trình Terminal.

Trước khi gửi bất kỳ báo cáo/ảnh nào, mở và kiểm tra nội dung. Thay bằng `<redacted>` đối với:

- `?token=...`, `Auth Token`, URL truy cập có token.
- IP LAN/public, tên máy/tên miền tailnet, email hoặc tên tài khoản nếu cần giữ riêng tư.
- Tên file, đường dẫn hoặc nội dung cá nhân xuất hiện trong ảnh/log.

Không gửi nguyên Viewer URL để báo lỗi. Có thể mô tả dạng `http://<host>:7442/?token=<redacted>`.

## 8. Xử lý nhanh theo triệu chứng

| Triệu chứng | Kiểm tra tiếp theo |
| --- | --- |
| Không có hộp thoại GNOME | Chạy bằng user trong Terminal của phiên GNOME Wayland; kiểm tra portal/session bus ở phần 7; không dùng sudo |
| Hủy cấp quyền rồi host thoát | Đây là hành vi mong đợi; chạy lại khi sẵn sàng cấp quyền |
| Viewer không mở được trang | Kiểm tra cùng LAN, URL/IP/cổng, host còn chạy và thiết bị không ở Wi-Fi khách; xem firewall bằng `sudo ufw status verbose` nếu dùng UFW |
| Trang mở được nhưng không có video | Ghi trạng thái kết nối, chờ vài giây rồi tạo thay đổi trên desktop; kiểm tra encoder/frame/error trong `tailremote status`; kiểm tra đường UDP giữa viewer và host |
| Lỗi encoder hoặc frames không tăng | Ghi GPU/driver và thông báo chính xác; xác nhận có NVENC/VA-API. Không tự thay driver chỉ để che lỗi |
| Có hình nhưng điều khiển không được | Xác nhận đã cấp cả keyboard/pointer; thử nhấp để focus viewer; kiểm tra accessibility và log |
| Bấm lệch vị trí | Ghi màn hình được chọn, độ phân giải, scale, kích thước viewer và thao tác tại bốn góc |
| Không có âm thanh | Bật audio viewer nếu có, nhấp vào trang để cho phép phát, kiểm tra mute/tab/thiết bị xuất âm thanh và PipeWire |
| Clipboard báo không hỗ trợ/HTTP 501 | Ghi thông báo và phiên bản Ubuntu; có thể portal chưa có Clipboard. Nếu đang dùng HTTP LAN, thử thêm lượt HTTPS đã cấu hình để tách hạn chế trình duyệt |
| Dừng chia sẻ rồi không kết nối lại được | Chạy lại host và cấp quyền mới; đây là yêu cầu của phiên portal hiện tại |
| Cổng đang được sử dụng | Kiểm tra có host/dịch vụ khác đang chạy; dừng đúng tiến trình trước khi thử, không kill tiến trình không xác định |

Không mở cổng router ra Internet, không tắt toàn bộ firewall và không đổi VPN/chính sách mạng quản lý để thử. Nếu cần sửa firewall trên máy cá nhân, ghi cấu hình hiện tại và chỉ thêm rule hẹp sau khi được chủ máy đồng ý.

## 9. Mẫu kết quả gửi lại

Sao chép và điền phần dưới vào tin nhắn hoặc file báo cáo:

```text
1807TailRemote — Ket qua thu Ubuntu GNOME

Ngay/gio thu:
Ubuntu:
GNOME / Session (Wayland):
CPU architecture:
GPU va driver:
TailRemote --version:
Nguon ban thu (ZIP/commit/ten goi):
Man hinh / do phan giai / scale:
Viewer: thiet bi + he dieu hanh + trinh duyet/phien ban:
Mang: LAN Direct / Tailscale HTTPS:

T01 Desktop tinh:
T02 Video/chuyen dong:
T03 Vi tri chuot/HiDPI:
T04 Bam/keo/cuon:
T05 Ban phim/modifier:
T06 Alt+Tab/Super:
T07 Am thanh:
T08 Gui file Downloads/Desktop:
T09 Hash file:
T10 Clipboard hai chieu:
T11 Ket noi lai:
T12 Thu hoi quyen:
T13 Cap quyen lai:
T14 Huy cap quyen:
T15 Chay 15 phut:

Thu mo rong (dien thoai/da man hinh/HTTPS/service/giu thuc):

Loi quan trong nhat:
Buoc tai hien:
1.
2.
3.
Mong doi:
Thuc te:
Tan suat (vi du 3/3 lan):
Thong bao loi nguyen van (da che thong tin rieng):
File/anh dinh kem (da kiem tra va che token):
```

## 10. Kết thúc và dọn môi trường thử

- Nếu host chạy trong Terminal: nhấn Ctrl+C.
- Nếu bật dịch vụ: chạy `systemctl --user disable --now tailremote-host.service`.
- Đóng viewer; kiểm tra chỉ báo chia sẻ GNOME đã kết thúc.
- Nếu muốn gỡ ứng dụng: `sudo apt-get remove tailremote`. Không cần gỡ dependency GPU/hệ thống chỉ vì kết thúc lượt thử.
- Giữ lại bộ mã nguồn và log đã che thông tin để có thể thử bản sửa tiếp theo.

Lượt thử tối thiểu hoàn chỉnh gồm cài đúng backend GNOME và T01–T15. Đánh dấu riêng những mục không được môi trường hỗ trợ; không ghi Đạt cho mục chưa thực hiện.
