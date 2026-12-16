# TailRemote Windows — bàn giao cho Agent 6.1 Sol

Mục tiêu bản nội bộ là hai máy Windows chạy TailRemote cùng LAN có thể tìm nhau, xin phép và kết nối lại dù chưa cài Tailscale. Triển khai Windows trước. Ghi lại giao thức để macOS và Linux có thể hỗ trợ sau.

## Phạm vi đã chốt

Ba mục [LAN-01 đến LAN-03](TECH_DEBT.md#lan-discovery--before-commercial-release) để dành cho bản thương mại. Bản này bật LAN Discovery mặc định, kể cả trên mạng Public. Tôn trọng lựa chọn tắt sau đó. Khi được duyệt, dùng công tắc Share This PC hiện có ở phạm vi toàn máy. Hộp thoại phải nói rõ chia sẻ sẽ tiếp tục bật sau khi ngắt phiên và các máy khác có quyền hiện hành cũng có thể kết nối. Không tự đổi cấu hình Tailscale hoặc mở cổng Internet.

## Hành vi mong đợi

| Trạng thái máy B | Khi A chọn B trong My Devices |
| --- | --- |
| Tạm ngừng kết nối hoặc đã chặn A | Từ chối ngay, không hiện yêu cầu, không thử đường khác để vượt hạn chế |
| Chưa cấp quyền cho A trong luồng LAN mới | Hiện Yêu cầu kết nối dù B đang chia sẻ hay chưa |
| Đã nhớ A và B đang chia sẻ | Kết nối không hỏi lại |
| Đã nhớ A và B tắt chia sẻ | Tự bật nếu B cho phép A tự bật, nếu không thì hỏi lại |
| B ngủ hoặc thoát | Chỉ hiện Đánh thức nếu có dữ liệu Wake-on-LAN phù hợp |

Giữ nguyên luồng truy cập Tailscale và Direct Network cũ. Quyền mới áp dụng một chiều. Tách tìm máy, cho phép máy khác tìm thấy và nhận yêu cầu. Khi ngừng nhận yêu cầu, hủy yêu cầu đang chờ. Khi tạm ngừng mọi kết nối, chặn cả phiên mới từ máy đã lưu và ngắt các phiên đang hoạt động.

Host kiểm tra chính sách chung trước khi tạo phiên trên mọi đường. Tạm ngừng có hiệu lực toàn máy. Chặn và thu hồi theo danh tính đã xác thực. Nếu không xác nhận được cùng danh tính trên đường dự phòng, dừng chuyển đường. Phiên cũ dùng cơ chế xác thực độc lập không được kế thừa quyền đã lưu của luồng mới.

## Thứ tự thực hiện

1. **Khảo sát và kiểm thử nền.** Theo dõi công tắc chia sẻ từ panel tới host, xác định cách bật LAN khi thiếu Tailscale. Kiểm tra Direct Network ở windows/host/Host.cpp, HostRoutes.cpp và HostSessionRoutes.cpp. Ghi lại kết quả build và test trước sửa. Giữ API quản trị chỉ dành cho máy cục bộ.
2. **Tách nguồn thiết bị.** Trong Host.cpp bỏ điều kiện trả toàn bộ danh sách rỗng khi thiếu net.authority, chỉ bỏ qua nguồn Tailscale. Trong windows/panel/PanelActions.cpp cho phép làm mới nền khi chỉ có LAN. Giữ Peer.cpp cho Tailscale và cache Wake-on-LAN. Mở rộng Model.h với ID cài đặt, đường khả dụng, trạng thái chia sẻ và khả năng nhận yêu cầu. Hỗ trợ phản hồi cũ thiếu trường mới.
3. **Tìm và gộp.** Dùng mDNS/DNS-SD với _tailremote._tcp.local, phiên bản, ID ngẫu nhiên ổn định và cổng. Dịch vụ nền chỉ công bố dữ liệu tối thiểu và nhận yêu cầu khi chia sẻ tắt. Xác nhận dịch vụ trước khi hiện. Không quét dải IP, không công bố token, MAC hay quyền. Loại máy mình, gộp LAN và Tailscale theo ID, giữ hai máy trùng tên riêng biệt. Xóa đường hết hạn khi đổi mạng. Thêm nhập IP thủ công khi multicast bị chặn.
4. **Xin phép.** A gửi yêu cầu có ID riêng và thấy trạng thái đang chờ cùng nút Hủy. B thấy tên, nguồn, mã đối chiếu trên cả hai máy, lựa chọn ghi nhớ mặc định bỏ chọn và nút Chấp nhận hoặc Từ chối. Phím tắt chỉ hoạt động khi hộp thoại có tiêu điểm. Hết hạn sau 30 giây. Giới hạn yêu cầu lặp và bỏ qua phản hồi muộn. Không nhận phê duyệt mới khi màn hình khóa. Chỉ bật chia sẻ sau khi duyệt. Nếu bật thất bại, báo lỗi và không lưu quyền.
5. **Ghi nhớ và quản lý.** Dùng thông tin xác thực ngẫu nhiên riêng cho từng máy đã duyệt, lưu bảo vệ bằng Windows DPAPI. Không dùng IP, tên, ID quảng bá hay token Direct dùng chung để cấp quyền lâu dài. Direct hiện dùng HTTP nên cần kênh bảo mật xác thực trước khi trao thông tin bí mật. Không đưa bí mật vào mDNS, URL hay nhật ký. Nếu chưa có kênh an toàn, giữ yêu cầu xác nhận và báo phần ghi nhớ chưa hoàn thành. Không triển khai ghép đôi bằng cặp khóa ở giai đoạn này.
6. **Giao diện.** Cập nhật PanelDraw.cpp, PanelLayout.cpp, PanelActions.cpp, PanelUia.cpp và I18n. Hiện LAN hoặc Tailscale, độ trễ nếu đo được, trạng thái tin cậy, nút phù hợp. Settings có danh sách máy được phép, đổi tên, lần kết nối cuối, quyền tự kết nối và tự bật chia sẻ, ngắt phiên, thu hồi từng máy hoặc tất cả, chặn và bỏ chặn. Thu hồi phải vô hiệu hóa quyền cũ ngay. Thêm lịch sử, trạng thái đang điều khiển và nút ngắt tại B.
7. **Chọn đường và phục hồi.** Ưu tiên LAN đã xác thực. Khi lỗi đường truyền, thử Tailscale nếu cùng thiết bị và chính sách cho phép. Không thử lại sau từ chối, hủy, hết hạn hay sai danh tính. Tránh hai thông báo cho một yêu cầu. Giữ khả năng đánh thức máy LAN đã lưu và xóa dữ liệu cũ khi quên máy.

## Nghiệm thu và bàn giao lại

Build x64 bằng `./windows/build.ps1 -Architecture x64` theo [hướng dẫn](DEVELOPMENT.md). Chạy các test Windows hiện có và bổ sung test cho gộp thiết bị, chuyển trạng thái yêu cầu, quyền đã lưu, thu hồi và chuyển đường. Kiểm tra thực tế với A, B và một máy C chưa được cấp quyền.

| Ca kiểm tra | Kết quả cần đạt |
| --- | --- |
| Không cài Tailscale, B tắt chia sẻ | A tìm thấy B, chấp nhận bật chia sẻ toàn máy, ngắt phiên vẫn bật |
| B từ chối, A hủy hoặc hết 30 giây | Không mở chia sẻ, không cấp quyền, không tự thử đường khác |
| A không chọn lưu rồi kết nối lại qua luồng mới | B được hỏi lại |
| Lưu A, đổi IP và khởi động lại | A vào lại theo quyền đã lưu, C trùng tên không được dùng quyền A. Đây là điều kiện bắt buộc để hoàn tất tính năng ghi nhớ và bản nội bộ |
| Thu hồi, chặn, tạm ngừng | Không dùng lại quyền cũ qua đường dự phòng |
| Hai đường, mất LAN, multicast bị chặn | Một dòng mỗi máy, thử đường phù hợp, nhập IP hoạt động |
| Tắt discovery và khởi động lại | Giữ lựa chọn, Tailscale vẫn hoạt động |
| Hồi quy | Kiểm tra viewer, clipboard, file, Wake-on-LAN và phiên bản cũ |

Agent trả lại danh sách file thay đổi, lệnh và kết quả kiểm thử, ca cần máy thật chưa chạy, rủi ro còn mở và liên kết ba khoản nợ. Không đánh dấu hoàn tất những ca chỉ mới mô phỏng.
