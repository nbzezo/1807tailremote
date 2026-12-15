# Bộ gõ khi điều khiển từ trình duyệt

Menu **Bộ gõ** trên thanh công cụ có ba lựa chọn, dùng được cả khi toàn màn hình:

- **Tự động** (mặc định): phím vật lý chuyển tới host; bàn phím ảo gửi văn bản Unicode. Hoạt động theo nguồn sự kiện, không theo loại thiết bị, nên máy tính bảng có bàn phím rời vẫn dùng được cả hai.
- **Gõ tại host**: chuyển phím vật lý trực tiếp. Chuyển bộ gõ trên máy xem sang English và bật bộ gõ ở host. Bàn phím ảo vẫn gửi văn bản vì không có mã phím vật lý đáng tin cậy.
- **Gõ tại trình duyệt**: ô nhập ẩn nhận văn bản/composition rồi gửi Unicode. Phím điều hướng và phím tắt vẫn chuyển tới host. Dùng bộ gõ trên máy xem và chuyển host sang English.

Lựa chọn được lưu trong localStorage theo origin của host, áp dụng chung cho các màn hình của host đó. Nếu truy cập cùng host bằng địa chỉ hoặc cổng khác, lựa chọn được lưu riêng. Khi storage bị chặn, lựa chọn vẫn hoạt động trong phiên hiện tại.

Khi thấy composition hoặc phím thay thế không có mã vật lý trong luồng chuyển phím, viewer nhắc một lần mỗi lần tải trang, kèm nút mở lựa chọn bộ gõ. Viewer không tự đổi chế độ trong lúc gõ, không đọc trạng thái UniKey/EVKey, không tự tắt bộ gõ hệ thống và không suy đoán ứng dụng đang mở ở host. Một số phím đã gửi trước khi phát hiện có thể cần được người dùng sửa lại.

## Kiểm tra thủ công trước khi phát hành

1. Windows + Chrome/Edge, lần lượt UniKey và EVKey, Telex/VNI: gõ `tiếng Việt`, sửa dấu giữa từ, giữ Backspace. Kiểm tra cả chế độ host (máy xem English) và trình duyệt (host English).
2. Bật bộ gõ ở cả hai máy trong chế độ Tự động: xác nhận có nhắc và nút Đổi bộ gõ, không tự chuyển chế độ. Đây là phát hiện dấu hiệu, không bảo đảm bắt được mọi bộ gõ.
3. Chế độ trình duyệt: kiểm tra Ctrl+C/X/V/A, phím mũi tên, Enter, Tab, Shift, emoji và composition. Chuyển cửa sổ khi đang giữ Ctrl rồi quay lại, kiểm tra không kẹt phím.
4. Lặp lại trong toàn màn hình; đổi chế độ, thoát/vào toàn màn hình, tải lại và chuyển màn hình host, kiểm tra lựa chọn còn giữ.
5. Android/iOS: mở bàn phím ảo, gõ tiếng Việt và xóa; trên thiết bị có bàn phím rời, dùng phím vật lý rồi bàn phím ảo trong chế độ Tự động.
6. Kiểm tra Notepad, trình duyệt, terminal và ứng dụng thực tế trên host. Tương thích Unicode và IME host cần kiểm chứng trên từng ứng dụng/hệ điều hành; unit test không thay thế được bước này.
