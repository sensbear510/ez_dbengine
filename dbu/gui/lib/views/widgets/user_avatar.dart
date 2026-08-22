// ignore_for_file: non_constant_identifier_names

/*
 * Copyrights (c) 2026 ezLink.io All rights reserved.
 * This source code may not be redistributed without the copyright owner's
 * written consent.
 *
 * @ Author : CHI-HSIUNG YANG
 * @ File   : user_avatar.dart
 */

import 'package:cached_network_image/cached_network_image.dart';
import 'package:flutter/material.dart';
import '../../toolbox/string_extensions.dart';

enum AvatarSize {
  small(24.0),
  medium(40.0),
  large(72.0);

  final double m_dbRadius;
  const AvatarSize(this.m_dbRadius);
}

/// Standardized User Avatar Widget with Smooth Scaling and Ratio Protection
class UserAvatar extends StatelessWidget {
  final String m_strPictUrl;
  final double m_dbRadius;

  const UserAvatar({
    super.key,
    required this.m_strPictUrl,
    this.m_dbRadius = 40.0,
  });

  factory UserAvatar.preset({
    Key? key,
    required String strPictUrl,
    AvatarSize size = AvatarSize.medium,
  }) {
    return UserAvatar(
      key: key,
      m_strPictUrl: strPictUrl,
      m_dbRadius: size.m_dbRadius,
    );
  }

  @override
  Widget build(BuildContext context) {
    final double dbDiameter = m_dbRadius * 2;

    // 1. Scaled & Anti-Aliased Default Avatar (notassign.png)
    Widget buildDefaultAvatar() {
      return ClipOval(
        child: Image.asset(
          'assets/images/notassign.png',
          width: dbDiameter,
          height: dbDiameter,
          fit: BoxFit.cover, // Maintain the original image proportions by center cropping; never stretch or distort.
          filterQuality: FilterQuality.medium, // Maintain smooth lines and anti-aliasing when shrinking large images.
        ),
      );
    }

    // 2. Resolve relative path into absolute HTTP URL
    final String strFullUrl = m_strPictUrl.toAbsoluteUrl();

    if (strFullUrl.isEmpty) {
      return buildDefaultAvatar();
    }

    // 3. Network Fetch with Same Scaling Standard
    return CachedNetworkImage(
      imageUrl: strFullUrl,
      width: dbDiameter,
      height: dbDiameter,

      // On Success: Render user image with identical scaling & anti-aliasing
      imageBuilder: (BuildContext context, ImageProvider imageProvider) {
        return ClipOval(
          child: Image(
            image: imageProvider,
            width: dbDiameter,
            height: dbDiameter,
            fit: BoxFit.cover,
            filterQuality: FilterQuality.medium,
          ),
        );
      },

      // While Loading & On Error: Render default avatar
      placeholder: (BuildContext context, String url) => buildDefaultAvatar(),
      errorWidget: (BuildContext context, String url, dynamic error) => buildDefaultAvatar(),
    );
  }
}
